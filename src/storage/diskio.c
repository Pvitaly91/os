#include "storage/block.h"
#include "storage/block_io.h"
#include "storage/metadata_lock.h"
#include "storage/wal3.h"
#include "storage/trace.h"
#include "ff.h"
#include "diskio.h"
#include <string.h>

_Static_assert(FF_VOLUMES == BLOCK_SLOTS && FF_MIN_SS == BLOCK_SIZE &&
               FF_MAX_SS == BLOCK_SIZE, "incompatible disk configuration");
_Static_assert(sizeof(LBA_t) == 8 && sizeof(UINT) == 4, "disk interface width");

static BlockDevice *slots[BLOCK_SLOTS];
static unsigned char ready[BLOCK_SLOTS];
static BlockTransaction selected[BLOCK_SLOTS];
static int selectedError[BLOCK_SLOTS];
// Optional sector redo journal. Only enabled by a formatter-created footer
// beyond the filesystem's declared geometry. Never allocates on foreign media.
// The physical-domain gate owns this state and the device throughout each call.
enum { WalPayload=8, WalTail=WalPayload+2 };
_Static_assert(WalTail==BLOCK_WAL_TAIL,"WAL geometry");
static Sector walLimit[BLOCK_SLOTS];
static const uint8_t walFooter[8]={'O','S','W','A','L','0','1','F'};
static const uint8_t walRecord[8]={'O','S','W','A','L','0','1','R'};
static const uint8_t wal2Footer[8]={'O','S','W','A','L','0','2','F'};
static const uint8_t wal2Record[8]={'O','S','W','A','L','0','2','R'};
static uint32_t wal_crc_update(uint32_t crc,const uint8_t* data,size_t n){
    while(n--){crc^=*data++;for(unsigned bit=0;bit<8;++bit)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}
    return crc;
}
static uint32_t wal_crc(const uint8_t* data,size_t n){return ~wal_crc_update(0xffffffffu,data,n);}
static uint32_t wal_u32(const uint8_t* b){return (uint32_t)b[0]|((uint32_t)b[1]<<8)|((uint32_t)b[2]<<16)|((uint32_t)b[3]<<24);}
static Sector wal_u64(const uint8_t* b){return (Sector)wal_u32(b)|((Sector)wal_u32(b+4)<<32);}
static void wal_put32(uint8_t* b,uint32_t n){for(unsigned i=0;i<4;++i){b[i]=(uint8_t)n;n>>=8;}}
static void wal_put64(uint8_t* b,Sector n){wal_put32(b,(uint32_t)n);wal_put32(b+4,(uint32_t)(n>>32));}
static int wal_geometry(BlockDevice* d,Sector limit){
    uint8_t b[BLOCK_SIZE];
    if(d->read(d->context,0,1,b)||b[510]!=0x55||b[511]!=0xaa)return 0;
    // The provisioner accepts only a superfloppy FAT32 or exFAT logical volume.
    // GPT/MBR partition slices also start at their own VBR.
    if(!memcmp(b+3,"EXFAT   ",8))return b[108]==9&&wal_u64(b+72)==limit;
    return !memcmp(b+82,"FAT32   ",8)&&b[11]==0&&b[12]==2&&wal_u32(b+32)==limit;
}
static int wal_clear(BlockDevice* d,Sector limit){
    uint8_t b[BLOCK_SIZE]={0};
    return d->write(d->context,limit,1,b)||d->sync(d->context);
}
/* A disk-backed overlay avoids allocating one large RAM buffer per volume.
   Only a single map sector per slot is resident. The physical-domain gate
   owns the overlay (including reads) until scope completion. */
typedef struct {
    Sector limit;
    uint32_t count,mapIndex,digest;
    uint8_t active,pending,error;
    uint8_t map[BLOCK_SIZE];
} MetadataBatch;
static MetadataBatch batches[BLOCK_SLOTS];
/* One WAL2 scope per volume until a multi-transaction format is available. */
static MetadataLease journalLeases[BLOCK_SLOTS];
static void wal2_reset(MetadataBatch* b){
    b->count=0;b->mapIndex=UINT32_MAX;b->digest=0;b->active=0;b->pending=0;b->error=0;
}
static Sector wal2_payload(const MetadataBatch* b,uint32_t i){return b->limit+1+BLOCK_WAL2_MAP+i;}
static uint8_t* wal2_entry(BlockDevice* d,MetadataBatch* b,uint32_t i,int extend){
    uint32_t page=i/32;
    if(page>=BLOCK_WAL2_MAP)return 0;
    if(extend&&!(i%32)){
        memset(b->map,0,sizeof b->map);b->mapIndex=page;
    }else if(b->mapIndex!=page){
        if(d->read(d->context,b->limit+1+page,1,b->map)){b->mapIndex=UINT32_MAX;return 0;}
        b->mapIndex=page;
    }
    return b->map+(i%32)*16;
}
/* Return -1 for I/O failure, 0 for absent, 1 for found. Search backwards
   so repeated modifications of a recently used metadata sector are cheap. */
static int wal2_find(BlockDevice* d,MetadataBatch* b,Sector lba,uint32_t* index){
    for(uint32_t i=b->count;i;){
        --i;uint8_t* e=wal2_entry(d,b,i,0);if(!e)return -1;
        if(wal_u64(e)==lba){*index=i;return 1;}
    }
    return 0;
}
static int wal2_stage(BlockDevice* d,MetadataBatch* b,Sector first,uint32_t count,const uint8_t* data){
    if(b->error)return -1;
    for(uint32_t n=0;n<count;++n){
        uint32_t i=0;int found=wal2_find(d,b,first+n,&i);
        if(found<0||(!found&&b->count==BLOCK_WAL2_MAX))goto fail;
        if(!found)i=b->count;
        if(d->write(d->context,wal2_payload(b,i),1,data+n*BLOCK_SIZE))goto fail;
        uint8_t* e=wal2_entry(d,b,i,!found);if(!e)goto fail;
        wal_put64(e,first+n);wal_put32(e+8,wal_crc(data+n*BLOCK_SIZE,BLOCK_SIZE));wal_put32(e+12,0);
        if(d->write(d->context,b->limit+1+b->mapIndex,1,b->map))goto fail;
        if(!found)++b->count;
    }
    return 0;
fail:
    b->error=1;return -1;
}
static int wal2_read(BlockDevice* d,MetadataBatch* b,Sector first,uint32_t count,uint8_t* data){
    if(b->error)return -1;
    if(d->read(d->context,first,count,data))return -1;
    for(uint32_t i=0;i<b->count;++i){
        uint8_t* e=wal2_entry(d,b,i,0);if(!e)return -1;
        Sector target=wal_u64(e);
        if(target>=first&&target-first<count){
            uint8_t* dest=data+(size_t)(target-first)*BLOCK_SIZE;
            if(d->read(d->context,wal2_payload(b,i),1,dest)||
               wal_crc(dest,BLOCK_SIZE)!=wal_u32(e+8))return -1;
        }
    }
    return 0;
}
/* Verify the entire descriptor list AND all payloads before applying any
   target sector. A single malformed record cannot trigger partial replay. */
static int wal2_verify(BlockDevice* d,MetadataBatch* b,uint32_t* digest){
    uint8_t data[BLOCK_SIZE];uint32_t crc=0xffffffffu;
    b->mapIndex=UINT32_MAX;
    for(uint32_t i=0;i<b->count;++i){
        uint8_t* e=wal2_entry(d,b,i,0);
        if(!e||wal_u64(e)>=b->limit||wal_u32(e+12)||
           d->read(d->context,wal2_payload(b,i),1,data)||wal_crc(data,sizeof data)!=wal_u32(e+8))return -1;
        crc=wal_crc_update(crc,e,16);
    }
    *digest=~crc;return 0;
}
static int wal2_apply(BlockDevice* d,MetadataBatch* b){
    if(!b->pending)return 0;
    uint32_t digest;uint8_t data[BLOCK_SIZE];
    if(wal2_verify(d,b,&digest)||digest!=b->digest)return -1;
    for(uint32_t i=0;i<b->count;++i){
        uint8_t* e=wal2_entry(d,b,i,0);if(!e)return -1;
        Sector target=wal_u64(e);uint32_t crc=wal_u32(e+8);
        if(d->read(d->context,wal2_payload(b,i),1,data)||wal_crc(data,sizeof data)!=crc||
           d->write(d->context,target,1,data))return -1;
    }
    if(d->sync(d->context)||wal_clear(d,b->limit))return -1;
    wal2_reset(b);return 0;
}
static int wal2_seal(BlockDevice* d,MetadataBatch* b){
    if(b->error)return -1;
    if(!b->count){wal2_reset(b);return 0;}
    uint8_t header[BLOCK_SIZE]={0};uint32_t digest;
    /* All direct file data and overlay payloads must precede the commit. */
    if(wal2_verify(d,b,&digest)||d->sync(d->context))return -1;
    memcpy(header,wal2Record,8);wal_put32(header+8,b->count);wal_put32(header+12,digest);
    wal_put64(header+16,b->limit);wal_put32(header+24,wal_crc(header,24));
    if(d->write(d->context,b->limit,1,header)||d->sync(d->context))return -1;
    b->active=0;b->pending=1;b->digest=digest;return 0;
}
int block_wal2_provision(BlockDevice* d){
    if(!d||!d->read||!d->write||!d->sync||d->sector_size!=BLOCK_SIZE||d->sectors<=BLOCK_WAL2_TAIL)return -1;
    Sector limit=d->sectors-BLOCK_WAL2_TAIL;
    if(!wal_geometry(d,limit))return -1;
    uint8_t footer[BLOCK_SIZE]={0},old[BLOCK_SIZE];
    for(Sector s=limit;s<d->sectors;++s){
        if(d->read(d->context,s,1,old))return -1;
        for(unsigned i=0;i<BLOCK_SIZE;++i)if(old[i])return -1;
    }
    memcpy(footer,wal2Footer,8);wal_put64(footer+8,limit);
    wal_put32(footer+16,BLOCK_WAL2_MAX);wal_put32(footer+20,wal_crc(footer,20));
    return d->write(d->context,d->sectors-1,1,footer)||d->sync(d->context)?-1:0;
}
static int wal2_open(unsigned slot,BlockDevice* d,const uint8_t* footer){
    MetadataBatch* b=&batches[slot];uint8_t header[BLOCK_SIZE];
    if(d->sectors<=BLOCK_WAL2_TAIL)return -1;
    Sector limit=d->sectors-BLOCK_WAL2_TAIL;
    if(wal_u64(footer+8)!=limit||wal_u32(footer+16)!=BLOCK_WAL2_MAX||
       wal_u32(footer+20)!=wal_crc(footer,20)||!wal_geometry(d,limit))return -1;
    b->limit=limit;wal2_reset(b);
    if(d->read(d->context,limit,1,header))return -1;
    int empty=1;for(unsigned i=0;i<BLOCK_SIZE;++i)if(header[i]){empty=0;break;}
    if(!empty){
        b->count=wal_u32(header+8);b->digest=wal_u32(header+12);
        if(memcmp(header,wal2Record,8)||!b->count||b->count>BLOCK_WAL2_MAX||
           wal_u64(header+16)!=limit||wal_u32(header+24)!=wal_crc(header,24)||
           !d->write||(d->status(d->context)&BLOCK_READ_ONLY))return -1;
        b->pending=1;
        if(wal2_apply(d,b))return -1;
    }
    walLimit[slot]=limit;return 0;
}
// Called only on an exclusive freshly formatted image after detaching the
// shortened formatting slice; the footer is persisted last.
int block_wal_provision(BlockDevice* d){
    if(!d||!d->read||!d->write||!d->sync||d->sector_size!=BLOCK_SIZE||d->sectors<=WalTail)return -1;
    Sector limit=d->sectors-WalTail;
    if(!wal_geometry(d,limit))return -1;
    uint8_t b[BLOCK_SIZE]={0},old[BLOCK_SIZE];
    // Never overwrite a pre-existing reserved area or an existing journal.
    for(Sector s=limit;s<d->sectors;++s){
        if(d->read(d->context,s,1,old))return -1;
        for(unsigned i=0;i<BLOCK_SIZE;++i)if(old[i])return -1;
    }
    if(wal_clear(d,limit))return -1;
    memcpy(b,walFooter,8);wal_put64(b+8,limit);wal_put32(b+16,wal_crc(b,16));
    return d->write(d->context,d->sectors-1,1,b)||d->sync(d->context)?-1:0;
}
static int wal_open(unsigned slot,BlockDevice* d){
    uint8_t b[BLOCK_SIZE],payload[WalPayload*BLOCK_SIZE];
    walLimit[slot]=0;
    batches[slot].limit=0;wal2_reset(&batches[slot]);
    wal3_reset(slot);
    if(d->sectors<=WalTail)return 0;
    if(d->read(d->context,d->sectors-1,1,b))return -1;
    if(!memcmp(b,"OSWAL03F",8))return wal3_open(slot,d,b,&walLimit[slot]);
    if(!memcmp(b,wal2Footer,8))return wal2_open(slot,d,b);
    if(memcmp(b,walFooter,8))return 0; // unprovisioned device
    const Sector limit=d->sectors-WalTail;
    if(wal_u64(b+8)!=limit||wal_u32(b+16)!=wal_crc(b,16)||!wal_geometry(d,limit))return -1;
    if(d->read(d->context,limit,1,b))return -1;
    int empty=1;for(unsigned i=0;i<BLOCK_SIZE;++i)if(b[i]){empty=0;break;}
    if(!empty){
        const Sector first=wal_u64(b+8);
        const uint32_t count=wal_u32(b+16),crc=wal_u32(b+20);
        if(memcmp(b,walRecord,8)||wal_u32(b+24)!=wal_crc(b,24)||!count||count>WalPayload||
           first>=limit||count>limit-first||!d->write||(d->status(d->context)&BLOCK_READ_ONLY)||
           d->read(d->context,limit+1,count,payload)||wal_crc(payload,count*BLOCK_SIZE)!=crc)return -1;
        // Idempotent replay. Do not clear the record until the target is durable.
        if(d->write(d->context,first,count,payload)||d->sync(d->context)||wal_clear(d,limit))return -1;
    }
    walLimit[slot]=limit;
    return 0;
}
static int wal_write(unsigned slot,BlockDevice* d,Sector first,uint32_t count,const uint8_t* data){
    const Sector limit=walLimit[slot];
    if(!limit)return d->write(d->context,first,count,data);
    while(count){
        uint32_t n=count>WalPayload?WalPayload:count;
        uint8_t b[BLOCK_SIZE]={0};
        memcpy(b,walRecord,8);wal_put64(b+8,first);wal_put32(b+16,n);
        wal_put32(b+20,wal_crc(data,n*BLOCK_SIZE));wal_put32(b+24,wal_crc(b,24));
        // Payload -> durable commit record -> durable target -> clear.
        if(d->write(d->context,limit+1,n,data)||d->sync(d->context)||
           d->write(d->context,limit,1,b)||d->sync(d->context)||
           d->write(d->context,first,n,data)||d->sync(d->context)||wal_clear(d,limit))return -1;
        first+=n;count-=n;data+=n*BLOCK_SIZE;
    }
    return 0;
}

static unsigned char domains[BLOCK_SLOTS],remote_safe[BLOCK_SLOTS];
/* Keep the public driver ABI intact. All mounted I/O, including the raw
   WAL callbacks, passes through this adapter. Partition callbacks below
   remain raw so a request never recursively enters its own queue. */
typedef struct { BlockDevice device; BlockDevice* raw; unsigned slot; } Binding;
static Binding bindings[BLOCK_SLOTS];
static int bound_init(BlockDevice* d){
    Binding* b=d->context;const int rc=b->raw->initialize(b->raw);
    d->sectors=b->raw->sectors;d->sector_size=b->raw->sector_size;return rc;
}
static unsigned bound_status(void* ctx){Binding* b=ctx;return b->raw->status(b->raw->context);}
static int bound_read(void* ctx,Sector first,uint32_t n,uint8_t* p){
    Binding* b=ctx;return block_io_execute(domains[b->slot],remote_safe[b->slot],b->raw,BLOCK_IO_READ,first,n,p,0);
}
static int bound_write(void* ctx,Sector first,uint32_t n,const uint8_t* p){
    Binding* b=ctx;return block_io_execute(domains[b->slot],remote_safe[b->slot],b->raw,BLOCK_IO_WRITE,first,n,0,p);
}
static int bound_sync(void* ctx){
    Binding* b=ctx;return block_io_execute(domains[b->slot],remote_safe[b->slot],b->raw,BLOCK_IO_FLUSH,0,0,0,0);
}
int block_configure_domain(unsigned slot,unsigned domain,int remote){
    if(slot>=BLOCK_SLOTS||!slots[slot]||domain>=32)return -1;
    domains[slot]=(unsigned char)domain;remote_safe[slot]=remote!=0;return 0;
}
uint32_t block_domains(uint32_t drive_mask){
    if(drive_mask==UINT32_MAX)return UINT32_MAX;
    uint32_t mask=0;
    for(unsigned i=0;i<26;++i)if(drive_mask&(1u<<i))mask|=1u<<(i>=2&&i-2<BLOCK_SLOTS?domains[i-2]:0);
    return mask?mask:1u;
}
int block_remote_safe(unsigned slot){return slot<BLOCK_SLOTS&&slots[slot]&&remote_safe[slot];}
typedef struct { BlockDevice device; BlockDevice* parent; Sector first,count; int read_only; } Slice;
static Slice slices[BLOCK_SLOTS];
/* Fixed metadata, lazily allocated clean pages. The budget is a policy
   rather than an I/O limit: cache misses always use the original driver. */
enum { CacheSlots=128 };
typedef struct {
    BlockDevice* dev; Sector first; uint8_t* data;
    uint32_t refs,stamp; uint16_t next; uint8_t valid,retired;
} CachePage;
static CachePage cache[CacheSlots];
static uint16_t buckets[256];
static BlockCacheHooks hooks;
static BlockCacheStats counters;
static unsigned char warm[BLOCK_SLOTS];
static uint32_t clockStamp;
/* One optional 4 KiB dirty run per active scratch-data phase. The physical
   domain reservation is the owner, including all aliases. No global spinlock
   is held over device I/O, and no dirty run outlives the phase. */
typedef struct {uint8_t* data;Sector first;uint32_t count,queued,flushes,failed;int error;} WriteBack;
static WriteBack writeback[BLOCK_SLOTS];
static void writeback_discard(unsigned slot){
    WriteBack* w=&writeback[slot];
    if(w->data)hooks.free(w->data);
    w->data=0;w->count=0;w->error=0;
}
void block_writeback_begin(unsigned slot){
    if(slot>=BLOCK_SLOTS||!block_remote_safe(slot)||!hooks.alloc||!hooks.budget||
       !hooks.budget()||writeback[slot].data)return;
    writeback[slot].data=hooks.alloc();
}
void block_writeback_stats(BlockWritebackStats* out){
    /* Only called after storage workers have stopped, or by host diagnostics. */
    memset(out,0,sizeof *out);
    for(unsigned i=0;i<BLOCK_SLOTS;++i){
        const WriteBack* w=&writeback[i];out->queued+=w->queued;out->flushes+=w->flushes;
        out->failed+=w->failed;out->active+=w->data!=0;
    }
}
static DRESULT writeback_flush(unsigned slot){
    WriteBack* w=&writeback[slot];
    if(w->error)return RES_ERROR;
    if(!w->count)return RES_OK;
    BlockDevice* d=slots[slot];const uint32_t n=w->count;w->count=0;
    if(!d||disk_status((BYTE)slot)&(STA_NOINIT|STA_PROTECT)||d->write(d->context,w->first,n,w->data)){
        w->error=1;++w->failed;return RES_ERROR;
    }
    ++w->flushes;trace_io("writeback_flush",slot,RES_OK,n,0);return RES_OK;
}
int block_writeback_end(unsigned slot,int commit){
    if(slot>=BLOCK_SLOTS)return -1;
    const int error=commit&&writeback_flush(slot)!=RES_OK;
    writeback_discard(slot);return error?-1:0;
}
static void cache_key(unsigned slot,Sector* sector,BlockDevice** dev){
    *dev=bindings[slot].raw;
    if(slices[slot].parent && *dev==&slices[slot].device){
        *sector+=slices[slot].first;*dev=slices[slot].parent;
    }
}
static unsigned cache_hash(BlockDevice* dev,Sector first){
    return (unsigned)(((size_t)dev>>4)^(first>>3)^(first>>19)^(first>>35))&255u;
}
static void cache_unlink(CachePage* p){
    uint16_t* link=&buckets[cache_hash(p->dev,p->first)];
    uint16_t index=(uint16_t)(p-cache+1);
    while(*link&&*link!=index)link=&cache[*link-1].next;
    if(*link)*link=p->next;
    p->next=0;
}
static void cache_free(CachePage* p){
    if(!p->data || p->refs)return;
    if(!p->retired)cache_unlink(p);
    hooks.free(p->data);memset(p,0,sizeof *p);--counters.pages;
}
static int cache_find(BlockDevice* dev,Sector first){
    for(uint16_t i=buckets[cache_hash(dev,first)];i;i=cache[i-1].next)
        if(cache[i-1].dev==dev&&cache[i-1].first==first)return (int)i-1;
    return -1;
}
static int cache_victim(void){
    int k=-1;uint32_t age=0;
    for(unsigned i=0;i<CacheSlots;++i){
        CachePage* p=&cache[i];
        if(p->data&&!p->refs&&(k<0||clockStamp-p->stamp>age)){k=(int)i;age=clockStamp-p->stamp;}
    }return k;
}
static void cache_evict(unsigned target){
    while(counters.pages>target){int k=cache_victim();if(k<0)break;cache_free(&cache[k]);++counters.evictions;}
}
void block_cache_init(const BlockCacheHooks* h){if(h)hooks=*h;}
void block_cache_warm(unsigned slot,int enable){if(slot<BLOCK_SLOTS)warm[slot]=enable!=0;}
int block_cache_enabled(void){return hooks.budget&&hooks.budget()!=0;}
unsigned block_cache_trim(unsigned target){
    if(!hooks.lock)return 0;uint32_t flags=hooks.lock();unsigned before=counters.pages;cache_evict(target);unsigned freed=before-counters.pages;hooks.unlock(flags);return freed;
}
void block_cache_stats(BlockCacheStats* out){
    if(!out)return;if(!hooks.lock){memset(out,0,sizeof *out);return;}
    uint32_t flags=hooks.lock();*out=counters;hooks.unlock(flags);
}
static void cache_invalidate(unsigned slot,Sector first,uint32_t count,int all){
    if(!hooks.lock||!slots[slot])return;
    BlockDevice* dev;cache_key(slot,&first,&dev);
    uint32_t flags=hooks.lock();
    for(unsigned i=0;i<CacheSlots;++i){
        CachePage* p=&cache[i];
        if(!p->data||p->retired||p->dev!=dev)continue;
        if(!all && (p->first<=first ? first-p->first>=BLOCK_CACHE_SECTORS : p->first-first>=count))continue;
        cache_unlink(p);p->retired=1;++counters.invalidations;cache_free(p);
    }
    hooks.unlock(flags);
}
static int cache_read(unsigned slot,Sector first,uint32_t count,uint8_t* data){
    if(!hooks.lock)return 0;
    BlockDevice* dev;cache_key(slot,&first,&dev);
    uint32_t flags=hooks.lock();
    /* Use only a complete hit; do not alter the destination on a miss. */
    if(count>BLOCK_CACHE_MAX_READ){hooks.unlock(flags);return 0;}
    for(uint32_t n=0;n<count;++n){
        Sector s=first+n;int k=cache_find(dev,s&~(Sector)7);
        if(k<0||!(cache[k].valid&(1u<<(s&7)))){++counters.misses;hooks.unlock(flags);return 0;}
    }
    for(uint32_t n=0;n<count;++n){
        Sector s=first+n;CachePage* p=&cache[cache_find(dev,s&~(Sector)7)];
        memcpy(data+n*BLOCK_SIZE,p->data+(unsigned)(s&7)*BLOCK_SIZE,BLOCK_SIZE);p->stamp=++clockStamp;
    }
    ++counters.hits;hooks.unlock(flags);return 1;
}
static void cache_fill(unsigned slot,Sector first,uint32_t count,const uint8_t* data){
    if(!hooks.lock||!warm[slot])return;
    BlockDevice* dev;cache_key(slot,&first,&dev);
    uint32_t flags=hooks.lock();
    unsigned budget=hooks.budget();if(budget>CacheSlots)budget=CacheSlots;
    cache_evict(budget);
    for(uint32_t n=0;n<count&&budget;++n){
        Sector s=first+n;int k=cache_find(dev,s&~(Sector)7);
        if(k<0){
            if(counters.pages>=budget){int v=cache_victim();if(v<0)break;cache_free(&cache[v]);++counters.evictions;}
            for(unsigned i=0;i<CacheSlots;++i)if(!cache[i].data){k=(int)i;break;}
            if(k<0)break;
            uint8_t* page=hooks.alloc();if(!page)break;
            CachePage* p=&cache[k];p->data=page;p->first=s&~(Sector)7;p->dev=dev;
            unsigned hash=cache_hash(dev,p->first);p->next=buckets[hash];buckets[hash]=(uint16_t)(k+1);
            if(++counters.pages>counters.peak)counters.peak=counters.pages;
        }
        CachePage* p=&cache[k];unsigned bit=1u<<(s&7);
        /* A pinned sector is never overwritten; new sectors occupy unused bytes. */
        if(!(p->valid&bit)){memcpy(p->data+(unsigned)(s&7)*BLOCK_SIZE,data+n*BLOCK_SIZE,BLOCK_SIZE);p->valid|=(uint8_t)bit;}
        p->stamp=++clockStamp;
    }
    hooks.unlock(flags);
}
int block_cache_pin(unsigned slot,const Sector* sectors,unsigned count,unsigned skip,unsigned bytes,BlockSnapshot* out){
    if(!out||!hooks.lock||slot>=BLOCK_SLOTS||!slots[slot]||out->count||!count||count>BLOCK_CACHE_MAX_READ||skip>=BLOCK_SIZE||
       !bytes||bytes>count*BLOCK_SIZE-skip||((bytes+skip+BLOCK_SIZE-1)/BLOCK_SIZE)!=count)return 0;
    uint32_t flags=hooks.lock();
    for(unsigned i=0;i<count;++i){
        Sector s=sectors[i];BlockDevice* dev;
        if(s>=slots[slot]->sectors){hooks.unlock(flags);return 0;}
        cache_key(slot,&s,&dev);int k=cache_find(dev,s&~(Sector)7);
        if(k<0||!(cache[k].valid&(1u<<(s&7)))){++counters.misses;hooks.unlock(flags);return 0;}
        out->entries[i]=(uint16_t)k;out->sectors[i]=cache[k].data+(unsigned)(s&7)*BLOCK_SIZE;
    }
    for(unsigned i=0;i<count;++i){CachePage* p=&cache[out->entries[i]];++p->refs;p->stamp=++clockStamp;}
    out->count=(uint16_t)count;out->skip=(uint16_t)skip;out->bytes=bytes;++counters.snapshots;++counters.pinned;
    hooks.unlock(flags);return 1;
}
void block_cache_copy(const BlockSnapshot* s,void* out){
    uint8_t* data=out;unsigned left=s->bytes,skip=s->skip;
    for(unsigned i=0;i<s->count&&left;++i){
        unsigned n=BLOCK_SIZE-skip;if(n>left)n=left;
        memcpy(data,s->sectors[i]+skip,n);data+=n;left-=n;skip=0;
    }
}
void block_cache_unpin(BlockSnapshot* s){
    if(!hooks.lock||!s->count)return;
    uint32_t flags=hooks.lock();
    for(unsigned i=0;i<s->count;++i){CachePage* p=&cache[s->entries[i]];if(--p->refs==0&&p->retired)cache_free(p);}
    --counters.pinned;s->count=0;s->bytes=0;hooks.unlock(flags);
}
static int slice_valid(const Slice* s) {
    return s->parent && s->parent->sector_size==BLOCK_SIZE && s->first<s->parent->sectors &&
        s->count<=s->parent->sectors-s->first && !(s->parent->status(s->parent->context)&BLOCK_OFFLINE);
}
static int slice_init(BlockDevice* d){return slice_valid(d->context)?0:-1;}
static unsigned slice_status(void* ctx){
    Slice* s=ctx;
    return slice_valid(s)?s->parent->status(s->parent->context)|(s->read_only||!s->parent->write?BLOCK_READ_ONLY:0):BLOCK_OFFLINE;
}
static int slice_read(void* ctx,Sector first,uint32_t count,uint8_t* data){
    Slice* s=ctx;
    if(!data||!count||!slice_valid(s)||first>=s->count||count>s->count-first)return -1;
    return s->parent->read(s->parent->context,s->first+first,count,data);
}
static int slice_write(void* ctx,Sector first,uint32_t count,const uint8_t* data){
    Slice* s=ctx;
    if(!data||!count||slice_status(ctx)&(BLOCK_OFFLINE|BLOCK_READ_ONLY)||first>=s->count||count>s->count-first)return -1;
    return s->parent->write(s->parent->context,s->first+first,count,data);
}
static int slice_sync(void* ctx){
    Slice* s=ctx;return !slice_valid(s)?-1:s->parent->sync(s->parent->context);
}

int block_bind(unsigned slot, BlockDevice *dev) {
    if (slot >= BLOCK_SLOTS || slots[slot] || !dev ||
        dev->sector_size != BLOCK_SIZE || !dev->initialize || !dev->status ||
        !dev->read || !dev->sync) return -1;
    Binding* b=&bindings[slot];
    b->slot=slot;b->raw=dev;
    b->device=(BlockDevice){b,dev->sector_size,dev->sectors,bound_init,bound_status,bound_read,dev->write?bound_write:0,bound_sync};
    slots[slot] = &b->device;
    wal3_reset(slot);
    batches[slot].limit=0;wal2_reset(&batches[slot]);
    ready[slot] = 0;walLimit[slot]=0;domains[slot]=0;remote_safe[slot]=0;
    return 0;
}
int block_bind_partition(unsigned slot,BlockDevice* parent,Sector first,Sector count,int ro){
    if(slot>=BLOCK_SLOTS||slots[slot]||!parent||!parent->read||!parent->status||!parent->sync||
       parent->sector_size!=BLOCK_SIZE||!count||first>=parent->sectors||count>parent->sectors-first)return -1;
    Slice* s=&slices[slot];s->parent=parent;s->first=first;s->count=count;s->read_only=ro;
    s->device=(BlockDevice){s,BLOCK_SIZE,count,slice_init,slice_status,slice_read,slice_write,slice_sync};
    if(!slice_valid(s))return -1;
    return block_bind(slot,&s->device);
}

void block_detach(unsigned slot) {
    if (slot < BLOCK_SLOTS) {
        selected[slot].token=0;selectedError[slot]=0;
        if(journalLeases[slot].held)metadata_lock_release(&journalLeases[slot]);
        writeback_discard(slot);cache_invalidate(slot,0,0,1);warm[slot]=0;
        batches[slot].limit=0;wal2_reset(&batches[slot]);
        wal3_reset(slot);
        slots[slot] = 0;
        bindings[slot].raw=0;
        ready[slot] = 0;walLimit[slot]=0;domains[slot]=0;remote_safe[slot]=0;
        slices[slot].parent=0;
    }
}

int block_info(unsigned slot, BlockInfo* out) {
    if (!out || slot>=BLOCK_SLOTS || !slots[slot]) return 0;
    BlockDevice* dev=slots[slot];
    const unsigned flags=dev->status(dev->context);
    out->sectors=dev->sectors;
    out->sector_size=dev->sector_size;
    out->flags=flags|(!dev->write?BLOCK_READ_ONLY:0);
    out->ready=ready[slot] && !(flags&BLOCK_OFFLINE);
    return 1;
}

DSTATUS disk_status(BYTE slot) {
    if (slot >= BLOCK_SLOTS || !slots[slot]) return STA_NOINIT | STA_NODISK;
    BlockDevice *dev = slots[slot];
    unsigned flags = dev->status(dev->context);
    if (flags & BLOCK_OFFLINE) {
        ready[slot] = 0;
        return STA_NOINIT | STA_NODISK;
    }
    return (DSTATUS)((ready[slot] ? 0 : STA_NOINIT) |
        ((!dev->write || (flags & BLOCK_READ_ONLY)) ? STA_PROTECT : 0));
}

DSTATUS disk_initialize(BYTE slot) {
    if (slot >= BLOCK_SLOTS || !slots[slot]) return STA_NOINIT | STA_NODISK;
    /* An ambiguous publication can clear ready[] while another owner is
       still preparing. Remount must not reset that owner's bank; let it
       abort at the scheduler boundary first. */
    if(selected[slot].token||wal3_explicit(slot))return STA_NOINIT;
    MetadataLease lease={0};
    if(metadata_lock_try(slot,0,META_JOURNAL,&lease)!=1)return STA_NOINIT;
    BlockDevice *dev = slots[slot];
    writeback_discard(slot);cache_invalidate(slot,0,0,1);
    ready[slot] = dev->initialize(dev) == 0 && dev->sectors != 0 &&
                  dev->sector_size == BLOCK_SIZE && wal_open(slot,dev)==0;
    metadata_lock_release(&lease);
    return disk_status(slot);
}

static int metadata_fault(unsigned slot){
    ready[slot]=0;cache_invalidate(slot,0,0,1);return -1;
}
int block_metadata_pending(unsigned slot){
    return slot<BLOCK_SLOTS&&slots[slot]&&ready[slot]&&(batches[slot].pending||wal3_pending(slot));
}
/* Requires the caller's exclusive journal lease as well as the I/O gate. */
static int metadata_flush_locked(unsigned slot){
    if(slot>=BLOCK_SLOTS||!slots[slot]||!ready[slot])return -1;
    if(wal3_enabled(slot)){
        BlockTransaction t;if(wal3_implicit(slot,&t))return -1;
        return wal3_flush(slot,slots[slot])?metadata_fault(slot):0;
    }
    MetadataBatch* b=&batches[slot];
    if(b->active)return -1;
    if(!b->pending)return 0;
    BlockDevice* d=slots[slot];
    if(disk_status((BYTE)slot)&(STA_NOINIT|STA_PROTECT)||wal2_apply(d,b))return metadata_fault(slot);
    return 0;
}
int block_metadata_flush(unsigned slot){
    if(slot>=BLOCK_SLOTS)return -1;
    MetadataLease lease={0};
    if(metadata_lock_try(slot,0,META_JOURNAL,&lease)!=1)return -1;
    int result=metadata_flush_locked(slot);
    metadata_lock_release(&lease);return result;
}
int block_metadata_begin(unsigned slot){
    if(slot>=BLOCK_SLOTS||!slots[slot])return -1;
    if(wal3_enabled(slot)){
        BlockTransaction existing;
        if(disk_status((BYTE)slot)&(STA_NOINIT|STA_PROTECT)||wal3_explicit(slot)||wal3_implicit(slot,&existing)||
           metadata_lock_try(slot,0,META_JOURNAL,&journalLeases[slot])!=1)return -1;
        BlockTransaction t={0};int rc=writeback_flush(slot)!=RES_OK?BLOCK_TX_ERROR:wal3_begin(slot,slots[slot],&t,1);
        if(rc){metadata_lock_release(&journalLeases[slot]);if(rc==BLOCK_TX_RECOVERY)metadata_fault(slot);return -1;}return 1;
    }
    MetadataBatch* b=&batches[slot];
    if(!b->limit)return 0;
    if(!ready[slot])return -1;
    if(b->active||disk_status((BYTE)slot)&(STA_NOINIT|STA_PROTECT))return -1;
    if(metadata_lock_try(slot,0,META_JOURNAL,&journalLeases[slot])!=1)return -1;
    if(metadata_flush_locked(slot)||writeback_flush(slot)!=RES_OK){
        metadata_lock_release(&journalLeases[slot]);return -1;
    }
    wal2_reset(b);b->active=1;return 1;
}
int block_metadata_end(unsigned slot,int commit){
    if(slot>=BLOCK_SLOTS||!slots[slot])return -1;
    if(wal3_enabled(slot)){
        BlockTransaction t;if(!journalLeases[slot].held||!wal3_implicit(slot,&t))return -1;
        if(!commit)writeback_discard(slot);
        int failed=commit&&(!ready[slot]||writeback_flush(slot)!=RES_OK);
        int rc=wal3_end(slot,slots[slot],&t,commit&&!failed);
        metadata_lock_release(&journalLeases[slot]);if(!commit||rc||failed)cache_invalidate(slot,0,0,1);
        return rc||failed?metadata_fault(slot):0;
    }
    MetadataBatch* b=&batches[slot];
    if(!b->active)return b->limit?-1:0;
    if(!journalLeases[slot].held)return -1;
    if(!commit){
        /* No home metadata has been written. The caller must invalidate its
           private FatFs state, which may contain uncommitted allocations. */
        writeback_discard(slot);wal2_reset(b);cache_invalidate(slot,0,0,1);
        metadata_lock_release(&journalLeases[slot]);return 0;
    }
    if(!ready[slot]||writeback_flush(slot)!=RES_OK||wal2_seal(slots[slot],b)){
        b->active=0;metadata_lock_release(&journalLeases[slot]);return metadata_fault(slot);
    }
    metadata_lock_release(&journalLeases[slot]);
    return 0;
}

static DRESULT validate(BYTE slot, const void *data, LBA_t first, UINT count, int write) {
    if (slot >= BLOCK_SLOTS || !data || !count || count > SIZE_MAX / BLOCK_SIZE)
        return RES_PARERR;
    DSTATUS status = disk_status(slot);
    if (status & STA_NOINIT) return RES_NOTRDY;
    if (write && (status & STA_PROTECT)) return RES_WRPRT;
    Sector limit = walLimit[slot]?walLimit[slot]:slots[slot]->sectors;
    return first < limit && count <= limit - first ? RES_OK : RES_PARERR;
}

/* Explicit WAL3 transactions never inherit the FatFs implicit context.
   The caller reserves its storage domain for EACH call, not its lifetime. */
static int tx_lock(unsigned slot,MetadataLease* lease){
    if(slot>=BLOCK_SLOTS||!slots[slot]||!wal3_enabled(slot)||disk_status((BYTE)slot)&(STA_NOINIT|STA_PROTECT))return BLOCK_TX_ERROR;
    BlockTransaction t;if(wal3_implicit(slot,&t))return BLOCK_TX_CONFLICT;
    return metadata_lock_try(slot,0,META_JOURNAL,lease)==1?0:BLOCK_TX_CONFLICT;
}
static int tx_result(unsigned slot,MetadataLease* lease,int rc){
    if(rc==BLOCK_TX_RECOVERY)metadata_fault(slot);
    metadata_lock_release(lease);return rc;
}
int block_tx_begin(unsigned slot,BlockTransaction* t){
    if(!t||t->token)return BLOCK_TX_ERROR;MetadataLease lease={0};int r=tx_lock(slot,&lease);if(r)return r;
    if(writeback_flush(slot)!=RES_OK)return tx_result(slot,&lease,BLOCK_TX_ERROR);
    return tx_result(slot,&lease,wal3_begin(slot,slots[slot],t,0));
}
int block_tx_read(const BlockTransaction* t,Sector first,uint32_t count,uint8_t* data){
    if(!t||!t->token||t->slot>=BLOCK_SLOTS||validate((BYTE)t->slot,data,first,count,0)!=RES_OK)return BLOCK_TX_ERROR;
    MetadataLease lease={0};int r=tx_lock(t->slot,&lease);if(r)return r;
    return tx_result(t->slot,&lease,wal3_read(t->slot,slots[t->slot],t,first,count,data));
}
int block_tx_stage(const BlockTransaction* t,Sector first,uint32_t count,const uint8_t* data){
    if(!t||!t->token||t->slot>=BLOCK_SLOTS||validate((BYTE)t->slot,data,first,count,1)!=RES_OK)return BLOCK_TX_ERROR;
    MetadataLease lease={0};int r=tx_lock(t->slot,&lease);if(r)return r;
    return tx_result(t->slot,&lease,wal3_stage(t->slot,slots[t->slot],t,first,count,data));
}
int block_tx_reserve(const BlockTransaction* t,uint32_t first,uint32_t count){
    if(!t||!t->token)return BLOCK_TX_ERROR;MetadataLease lease={0};int r=tx_lock(t->slot,&lease);if(r)return r;
    return tx_result(t->slot,&lease,wal3_reserve(t->slot,slots[t->slot],t,first,count));
}
int block_tx_end(BlockTransaction* t,int commit){
    if(!t||!t->token||t->slot>=BLOCK_SLOTS)return BLOCK_TX_ERROR;unsigned slot=t->slot;
    if(selected[slot].token)return BLOCK_TX_CONFLICT;
    MetadataLease lease={0};int r;
    if(!commit){
        /* Aborting a private bank is RAM-only, even after media failure. */
        if(!slots[slot]||!wal3_enabled(slot)){t->token=0;return BLOCK_TX_ERROR;}
        r=metadata_lock_try(slot,0,META_JOURNAL,&lease)==1?0:BLOCK_TX_CONFLICT;
    }else r=tx_lock(slot,&lease);
    if(r)return r;
    r=wal3_end(slot,slots[slot],t,commit);t->token=0;
    if(commit)cache_invalidate(slot,0,0,1);
    return tx_result(slot,&lease,r);
}
int block_tx_available(unsigned slot){return slot<BLOCK_SLOTS&&slots[slot]&&ready[slot]&&wal3_enabled(slot);}
int block_tx_preparing(unsigned slot){return slot<BLOCK_SLOTS&&wal3_explicit(slot);}
int block_tx_select(const BlockTransaction* t){
    if(!t||t->slot>=BLOCK_SLOTS||!block_tx_available(t->slot)||selected[t->slot].token||!wal3_selectable(t->slot,t))return BLOCK_TX_ERROR;
    selected[t->slot]=*t;selectedError[t->slot]=0;return 0;
}
int block_tx_unselect(const BlockTransaction* t){
    if(!t||t->slot>=BLOCK_SLOTS||!t->token||selected[t->slot].token!=t->token||selected[t->slot].bank!=t->bank)return BLOCK_TX_ERROR;
    int rc=selectedError[t->slot];selected[t->slot].token=0;selectedError[t->slot]=0;return rc;
}
static DRESULT selected_result(unsigned slot,int rc){if(rc&&!selectedError[slot])selectedError[slot]=rc;return rc?RES_ERROR:RES_OK;}
int disk_transaction_active(BYTE slot){return slot<BLOCK_SLOTS&&selected[slot].token!=0;}
DRESULT disk_reserve_cluster(BYTE slot,DWORD first,DWORD count){
    if(!disk_transaction_active(slot))return RES_OK;
    return selected_result(slot,selectedError[slot]?selectedError[slot]:block_tx_reserve(&selected[slot],first,count));
}
void block_tx_stats(BlockTransactionStats* out){if(out)wal3_stats(out);}

DRESULT disk_read(BYTE slot, BYTE *data, LBA_t first, UINT count) {
    if(disk_transaction_active(slot))return selected_result(slot,selectedError[slot]?selectedError[slot]:block_tx_read(&selected[slot],first,count,data));
    DRESULT r = validate(slot, data, first, count, 0);
    if (r != RES_OK) return r;
    BlockDevice *dev = slots[slot];
    if(writeback_flush(slot)!=RES_OK)return RES_ERROR;
    if(wal3_enabled(slot)){
        BlockTransaction t;
        if(wal3_implicit(slot,&t))return wal3_read(slot,dev,&t,first,count,data)?RES_ERROR:RES_OK;
        if(wal3_pending(slot)){
            if(wal3_read(slot,dev,0,first,count,data)){metadata_fault(slot);return RES_ERROR;}return RES_OK;
        }
    }
    MetadataBatch* b=&batches[slot];
    if(b->active||b->pending){
        if(wal2_read(dev,b,first,count,data)){if(b->active)b->error=1;else metadata_fault(slot);return RES_ERROR;}
        return RES_OK;
    }
    if(cache_read(slot,first,count,data))return RES_OK;
    r=dev->read(dev->context,first,count,data)?RES_ERROR:RES_OK;
    if(r==RES_OK)cache_fill(slot,first,count,data);
    return r;
}

DRESULT disk_write(BYTE slot, const BYTE *data, LBA_t first, UINT count) {
    if(disk_transaction_active(slot))return selected_result(slot,selectedError[slot]?selectedError[slot]:block_tx_stage(&selected[slot],first,count,data));
    DRESULT r = validate(slot, data, first, count, 1);
    if (r != RES_OK) return r;
    BlockDevice *dev = slots[slot];
    if(writeback_flush(slot)!=RES_OK)return RES_ERROR;
    cache_invalidate(slot,first,count,0);
    if(wal3_enabled(slot)){
        BlockTransaction t={0};if(wal3_implicit(slot,&t))return wal3_stage(slot,dev,&t,first,count,data)?RES_ERROR:RES_OK;
        if(wal3_explicit(slot))return RES_ERROR;
        while(count){uint32_t n=count>BLOCK_WAL2_MAX?BLOCK_WAL2_MAX:count;
            if(block_metadata_begin(slot)!=1)return RES_ERROR;
            if(!wal3_implicit(slot,&t)||wal3_stage(slot,dev,&t,first,n,data)){block_metadata_end(slot,0);return RES_ERROR;}
            if(block_metadata_end(slot,1)||block_metadata_flush(slot))return RES_ERROR;
            first+=n;count-=n;data+=n*BLOCK_SIZE;
        }return RES_OK;
    }
    MetadataBatch* b=&batches[slot];
    if(b->active){
        return wal2_stage(dev,b,first,count,data)?RES_ERROR:RES_OK;
    }
    if(b->limit){
        MetadataLease lease={0};
        if(metadata_lock_try(slot,0,META_JOURNAL,&lease)!=1)return RES_ERROR;
        if(metadata_flush_locked(slot)){metadata_lock_release(&lease);return RES_ERROR;}
        /* Unscoped raw writes retain synchronous semantics. Only explicit
           scopes promise atomicity across separate non-adjacent requests. */
        while(count){
            uint32_t n=count>BLOCK_WAL2_MAX?BLOCK_WAL2_MAX:count;
            wal2_reset(b);b->active=1;
            if(wal2_stage(dev,b,first,n,data)||wal2_seal(dev,b)||wal2_apply(dev,b)){
                b->active=0;metadata_fault(slot);metadata_lock_release(&lease);return RES_ERROR;
            }
            first+=n;count-=n;data+=n*BLOCK_SIZE;
        }
        metadata_lock_release(&lease);
        return RES_OK;
    }
    r = wal_write(slot,dev,first,count,data) ? RES_ERROR : RES_OK;
    if(r!=RES_OK&&walLimit[slot]){ready[slot]=0;cache_invalidate(slot,0,0,1);}
    trace_io("disk_write",slot,r,count,0);
    return r;
}

DRESULT disk_write_data(BYTE slot,const BYTE* data,LBA_t first,UINT count){
    if(disk_transaction_active(slot))return disk_write(slot,data,first,count);
    DRESULT r=validate(slot,data,first,count,1);if(r!=RES_OK)return r;
    if(wal3_explicit(slot))return RES_ERROR;
    if(block_metadata_pending(slot)&&block_metadata_flush(slot))return RES_ERROR;
    if(batches[slot].active&&batches[slot].error)return RES_ERROR;
    WriteBack* w=&writeback[slot];
    if(!w->data||count>BLOCK_CACHE_SECTORS){
        if(writeback_flush(slot)!=RES_OK)return RES_ERROR;
        cache_invalidate(slot,first,count,0);
        BlockDevice* dev=slots[slot];
        return dev->write(dev->context,first,count,data)?RES_ERROR:RES_OK;
    }
    if(w->error)return RES_ERROR;
    if(w->count&&(first!=w->first+w->count||count>BLOCK_CACHE_SECTORS-w->count)){
        r=writeback_flush(slot);if(r!=RES_OK)return r;
    }
    cache_invalidate(slot,first,count,0);
    if(!w->count)w->first=first;
    memcpy(w->data+w->count*BLOCK_SIZE,data,count*BLOCK_SIZE);
    w->count+=count;w->queued+=count;return RES_OK;
}
DRESULT disk_ioctl(BYTE slot, BYTE cmd, void *out) {
    if (slot >= BLOCK_SLOTS || (!out && cmd != CTRL_SYNC)) return RES_PARERR;
    if (disk_status(slot) & STA_NOINIT) return RES_NOTRDY;
    BlockDevice *dev = slots[slot];
    const DWORD erase = 1;
    switch (cmd) {
    case CTRL_SYNC: {
        if(disk_transaction_active(slot))return selected_result(slot,selectedError[slot]?selectedError[slot]:(dev->sync(dev->context)?BLOCK_TX_ERROR:0));
        if(writeback_flush(slot)!=RES_OK)return RES_ERROR;
        if(block_metadata_pending(slot)&&block_metadata_flush(slot))return RES_ERROR;
        /* Inside an explicit FatFs operation sync is a staging barrier,
           not a publication. Only successful scope end writes the header. */
        if(batches[slot].active&&batches[slot].error)return RES_ERROR;
        DRESULT r = dev->sync(dev->context) ? RES_ERROR : RES_OK;
        trace_io("CTRL_SYNC",slot,r,0,0);
        return r;
    }
    case GET_SECTOR_SIZE: memcpy(out, &dev->sector_size, sizeof(WORD)); break;
    case GET_SECTOR_COUNT: {Sector limit=walLimit[slot]?walLimit[slot]:dev->sectors;memcpy(out,&limit,sizeof(LBA_t));break;}
    case GET_BLOCK_SIZE: memcpy(out, &erase, sizeof(erase)); break;
    default: return RES_PARERR;
    }
    return RES_OK;
}
