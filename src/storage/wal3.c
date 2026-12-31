#include "storage/wal3.h"
#include <string.h>

/* Banks are disjoint on disk. At publication all live read/write claims
   are compatible; pending banks cannot overlap in their write sets. A new
   claim first drains pending records, so recovery needs no ordering oracle. */
enum { Free, Preparing, Pending };
enum { WriteSector, ReadSector, ClusterRange };
typedef struct {
    uint32_t token,count,page,digest;
    uint8_t state,implicit,failed;
    uint8_t map[BLOCK_SIZE];
} Bank;
typedef struct {
    Sector limit;
    uint32_t nextToken;
    Bank banks[BLOCK_WAL3_BANKS];
    BlockTransactionStats stats;
} Volume;
static Volume volumes[BLOCK_SLOTS];
static const uint8_t footerMagic[8]={'O','S','W','A','L','0','3','F'};
static const uint8_t recordMagic[8]={'O','S','W','A','L','0','3','R'};
static uint32_t update(uint32_t c,const uint8_t* p,unsigned n){
    while(n--){c^=*p++;for(unsigned j=0;j<8;++j)c=(c>>1)^((0u-(c&1u))&0xedb88320u);}return c;
}
static uint32_t crc(const uint8_t* p,unsigned n){return ~update(~0u,p,n);}
static uint32_t get32(const uint8_t* p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static Sector get64(const uint8_t* p){return get32(p)|((Sector)get32(p+4)<<32);}
static void put32(uint8_t* p,uint32_t v){for(unsigned i=0;i<4;++i){p[i]=(uint8_t)v;v>>=8;}}
static void put64(uint8_t* p,Sector v){put32(p,(uint32_t)v);put32(p+4,(uint32_t)(v>>32));}
static int empty(const uint8_t* p){for(unsigned i=0;i<BLOCK_SIZE;++i)if(p[i])return 0;return 1;}
static int geometry(BlockDevice* d,Sector limit){
    uint8_t p[BLOCK_SIZE];if(d->read(d->context,0,1,p)||p[510]!=0x55||p[511]!=0xaa)return 0;
    if(!memcmp(p+3,"EXFAT   ",8))return p[108]==9&&get64(p+72)==limit;
    return !memcmp(p+82,"FAT32   ",8)&&p[11]==0&&p[12]==2&&get32(p+32)==limit;
}
static Sector base(const Volume* v,unsigned bank){return v->limit+(Sector)bank*BLOCK_WAL3_BANK;}
static Sector payload(const Volume* v,unsigned bank,unsigned i){return base(v,bank)+1+BLOCK_WAL2_MAP+i;}
static void clearBank(Bank* b){b->state=Free;b->implicit=b->failed=0;b->count=0;b->page=UINT32_MAX;}
void wal3_reset(unsigned slot){Volume* v=&volumes[slot];v->limit=0;for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i)clearBank(&v->banks[i]);}
int wal3_enabled(unsigned slot){return volumes[slot].limit!=0;}
int wal3_explicit(unsigned slot){Volume* v=&volumes[slot];for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i)if(v->banks[i].state==Preparing&&!v->banks[i].implicit)return 1;return 0;}
int wal3_pending(unsigned slot){Volume* v=&volumes[slot];for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i)if(v->banks[i].state==Pending)return 1;return 0;}
int wal3_implicit(unsigned slot,BlockTransaction* t){
    Volume* v=&volumes[slot];for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i){Bank* b=&v->banks[i];if(b->state==Preparing&&b->implicit){*t=(BlockTransaction){slot,i,b->token};return 1;}}return 0;
}
static Bank* owner(Volume* v,unsigned slot,const BlockTransaction* t){
    if(!t||t->slot!=slot||!t->token||t->bank>=BLOCK_WAL3_BANKS)return 0;
    Bank* b=&v->banks[t->bank];return b->state==Preparing&&b->token==t->token?b:0;
}
int wal3_selectable(unsigned slot,const BlockTransaction* t){
    Bank* b=owner(&volumes[slot],slot,t);return b&&!b->implicit&&!b->failed;
}
static uint8_t* entry(Volume* v,BlockDevice* d,unsigned bank,unsigned i,int extend){
    Bank* b=&v->banks[bank];unsigned page=i/32;if(page>=BLOCK_WAL2_MAP)return 0;
    if(extend&&!(i%32)){memset(b->map,0,BLOCK_SIZE);b->page=page;}
    else if(b->page!=page){if(d->read(d->context,base(v,bank)+1+page,1,b->map)){b->page=UINT32_MAX;return 0;}b->page=page;}
    return b->map+(i%32)*16;
}
static int save(Volume* v,BlockDevice* d,unsigned bank,unsigned i,Sector key,uint32_t value,unsigned kind,int append){
    Bank* b=&v->banks[bank];uint8_t* e=entry(v,d,bank,i,append);if(!e)return -1;
    put64(e,key);put32(e+8,value);put32(e+12,kind);
    if(d->write(d->context,base(v,bank)+1+b->page,1,b->map))return -1;
    if(append)++b->count;return 0;
}
static int find(Volume* v,BlockDevice* d,unsigned bank,Sector sector,unsigned* index,unsigned* kind){
    Bank* b=&v->banks[bank];for(unsigned i=b->count;i;){--i;uint8_t* e=entry(v,d,bank,i,0);if(!e)return -1;
        unsigned k=get32(e+12);if(k!=ClusterRange&&get64(e)==sector){*index=i;*kind=k;return 1;}}
    return 0;
}
static int verify(Volume* v,BlockDevice* d,unsigned bank,uint32_t* digest){
    Bank* b=&v->banks[bank];uint8_t data[BLOCK_SIZE];uint32_t c=~0u;b->page=UINT32_MAX;
    for(unsigned i=0;i<b->count;++i){uint8_t* e=entry(v,d,bank,i,0);if(!e)return -1;
        unsigned kind=get32(e+12);Sector key=get64(e);uint32_t value=get32(e+8);
        if(kind==ClusterRange){if(key<2||key>UINT32_MAX||!value||value-1>UINT32_MAX-key)return -1;}
        else if(kind>ReadSector||key>=v->limit||d->read(d->context,payload(v,bank,i),1,data)||crc(data,BLOCK_SIZE)!=value)return -1;
        c=update(c,e,16);
    }*digest=~c;return 0;
}
static int validatePending(Volume* v,BlockDevice* d){
    for(unsigned a=0;a<BLOCK_WAL3_BANKS;++a){Bank* b=&v->banks[a];if(b->state!=Pending)continue;
        uint32_t digest;if(verify(v,d,a,&digest)||digest!=b->digest)return -1;
        for(unsigned i=0;i<b->count;++i){uint8_t* e=entry(v,d,a,i,0);if(!e)return -1;if(get32(e+12)!=WriteSector)continue;Sector s=get64(e);
            for(unsigned j=0;j<a;++j)if(v->banks[j].state==Pending){unsigned index,kind;int found=find(v,d,j,s,&index,&kind);if(found<0||(found&&kind==WriteSector))return -1;}}
    }return 0;
}
int wal3_flush(unsigned slot,BlockDevice* d){
    Volume* v=&volumes[slot];if(!wal3_pending(slot))return 0;
    if(!d->write||(d->status(d->context)&BLOCK_READ_ONLY)||validatePending(v,d))return -1;
    uint8_t data[BLOCK_SIZE];
    for(unsigned bank=0;bank<BLOCK_WAL3_BANKS;++bank){Bank* b=&v->banks[bank];if(b->state!=Pending)continue;
        for(unsigned i=0;i<b->count;++i){uint8_t* e=entry(v,d,bank,i,0);if(!e)return -1;if(get32(e+12)!=WriteSector)continue;
            if(d->read(d->context,payload(v,bank,i),1,data)||crc(data,BLOCK_SIZE)!=get32(e+8)||d->write(d->context,get64(e),1,data))return -1;}
        if(d->sync(d->context))return -1;memset(data,0,sizeof data);
        if(d->write(d->context,base(v,bank),1,data)||d->sync(d->context))return -1;
        clearBank(b);
    }return 0;
}
int block_wal3_provision(BlockDevice* d){
    if(!d||!d->read||!d->write||!d->sync||d->sector_size!=BLOCK_SIZE||d->sectors<=BLOCK_WAL3_TAIL)return -1;
    Sector limit=d->sectors-BLOCK_WAL3_TAIL;uint8_t p[BLOCK_SIZE];if(!geometry(d,limit))return -1;
    for(Sector i=limit;i<d->sectors;++i)if(d->read(d->context,i,1,p)||!empty(p))return -1;
    memset(p,0,sizeof p);memcpy(p,footerMagic,8);put64(p+8,limit);put32(p+16,BLOCK_WAL3_BANKS);put32(p+20,BLOCK_WAL2_MAX);put32(p+24,crc(p,24));
    return d->write(d->context,d->sectors-1,1,p)||d->sync(d->context)?-1:0;
}
int wal3_open(unsigned slot,BlockDevice* d,const uint8_t* footer,Sector* limit){
    if(d->sectors<=BLOCK_WAL3_TAIL)return -1;Volume* v=&volumes[slot];Sector n=d->sectors-BLOCK_WAL3_TAIL;
    if(memcmp(footer,footerMagic,8)||get64(footer+8)!=n||get32(footer+16)!=BLOCK_WAL3_BANKS||get32(footer+20)!=BLOCK_WAL2_MAX||get32(footer+24)!=crc(footer,24)||!geometry(d,n))return -1;
    v->limit=n;uint8_t p[BLOCK_SIZE];
    for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i){Bank* b=&v->banks[i];if(d->read(d->context,base(v,i),1,p))return -1;if(empty(p))continue;
        b->count=get32(p+8);b->digest=get32(p+12);
        if(memcmp(p,recordMagic,8)||!b->count||b->count>BLOCK_WAL2_MAX||get64(p+16)!=n||get32(p+24)!=i||get32(p+28)!=crc(p,28))return -1;
        b->state=Pending;}
    if(wal3_flush(slot,d))return -1;*limit=n;return 0;
}
static int reject(Volume* v,Bank* b,int rc){if(b)b->failed=1;if(rc==BLOCK_TX_CONFLICT)++v->stats.conflicts;if(rc==BLOCK_TX_FULL)++v->stats.full;return rc;}
int wal3_begin(unsigned slot,BlockDevice* d,BlockTransaction* t,int implicit){
    Volume* v=&volumes[slot];BlockTransaction other;
    if(!v->limit||!t||t->token)return BLOCK_TX_ERROR;
    if(wal3_implicit(slot,&other)||(implicit&&wal3_explicit(slot)))return reject(v,0,BLOCK_TX_CONFLICT);
    if(wal3_flush(slot,d))return BLOCK_TX_RECOVERY;
    for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i){Bank* b=&v->banks[i];if(b->state!=Free)continue;
        if(v->nextToken==UINT32_MAX)return BLOCK_TX_ERROR;
        clearBank(b);b->state=Preparing;b->implicit=implicit!=0;b->token=++v->nextToken;*t=(BlockTransaction){slot,i,b->token};
        ++v->stats.begun;unsigned active=0;for(unsigned j=0;j<BLOCK_WAL3_BANKS;++j)active+=v->banks[j].state==Preparing;
        if(active>v->stats.peak)v->stats.peak=active;return BLOCK_TX_OK;}
    return reject(v,0,BLOCK_TX_FULL);
}
/* Only explicit transactions participate in independent sector claims;
   the implicit FatFs scope is exclusive against all explicit scopes. */
static int claim(Volume* v,BlockDevice* d,unsigned bank,Sector s,int write){
    for(unsigned j=0;j<BLOCK_WAL3_BANKS;++j){if(j==bank||v->banks[j].state!=Preparing)continue;
        unsigned index,kind;int f=find(v,d,j,s,&index,&kind);if(f<0)return BLOCK_TX_ERROR;if(f&&(write||kind==WriteSector))return BLOCK_TX_CONFLICT;}
    return BLOCK_TX_OK;
}
int wal3_reserve(unsigned slot,BlockDevice* d,const BlockTransaction* t,uint32_t first,uint32_t count){
    Volume* v=&volumes[slot];Bank* b=owner(v,slot,t);if(!b||b->failed)return BLOCK_TX_ERROR;
    if(first<2||!count||count-1>UINT32_MAX-first)return reject(v,b,BLOCK_TX_ERROR);
    if(wal3_flush(slot,d))return reject(v,b,BLOCK_TX_RECOVERY);
    for(unsigned j=0;j<BLOCK_WAL3_BANKS;++j){Bank* other=&v->banks[j];if(other->state!=Preparing)continue;
        for(unsigned i=0;i<other->count;++i){uint8_t* e=entry(v,d,j,i,0);if(!e)return reject(v,b,BLOCK_TX_ERROR);
            if(get32(e+12)!=ClusterRange)continue;Sector s=get64(e);uint32_t n=get32(e+8);
            if(s==first&&n==count&&j==t->bank)return BLOCK_TX_OK;
            if(j!=t->bank&&(Sector)first<s+n&&s<(Sector)first+count)return reject(v,b,BLOCK_TX_CONFLICT);}}
    if(b->count==BLOCK_WAL2_MAX)return reject(v,b,BLOCK_TX_FULL);
    return save(v,d,t->bank,b->count,first,count,ClusterRange,1)?reject(v,b,BLOCK_TX_ERROR):0;
}
static int readOverlay(Volume* v,BlockDevice* d,unsigned bank,Sector first,uint32_t count,uint8_t* data){
    Bank* b=&v->banks[bank];for(unsigned i=0;i<b->count;++i){uint8_t* e=entry(v,d,bank,i,0);if(!e)return -1;
        Sector s=get64(e);if(get32(e+12)==WriteSector&&s>=first&&s-first<count){uint8_t* p=data+(size_t)(s-first)*BLOCK_SIZE;
            if(d->read(d->context,payload(v,bank,i),1,p)||crc(p,BLOCK_SIZE)!=get32(e+8))return -1;}}
    return 0;
}
int wal3_read(unsigned slot,BlockDevice* d,const BlockTransaction* t,Sector first,uint32_t count,uint8_t* data){
    Volume* v=&volumes[slot];Bank* b=t?owner(v,slot,t):0;
    if(t&&(!b||b->failed))return BLOCK_TX_ERROR;
    if(!b||b->implicit){if(d->read(d->context,first,count,data))return reject(v,b,BLOCK_TX_ERROR);
        for(unsigned j=0;j<BLOCK_WAL3_BANKS;++j)if(v->banks[j].state==Pending||(b&&j==t->bank))if(readOverlay(v,d,j,first,count,data))return reject(v,b,BLOCK_TX_ERROR);return 0;}
    if(wal3_flush(slot,d))return reject(v,b,BLOCK_TX_RECOVERY);
    for(unsigned n=0;n<count;++n){Sector s=first+n;unsigned i,kind;uint8_t* p=data+(size_t)n*BLOCK_SIZE;int f=find(v,d,t->bank,s,&i,&kind);
        if(f<0)return reject(v,b,BLOCK_TX_ERROR);
        if(f){uint8_t* e=entry(v,d,t->bank,i,0);if(!e||d->read(d->context,payload(v,t->bank,i),1,p)||crc(p,BLOCK_SIZE)!=get32(e+8))return reject(v,b,BLOCK_TX_ERROR);continue;}
        int r=claim(v,d,t->bank,s,0);if(r)return reject(v,b,r);if(b->count==BLOCK_WAL2_MAX)return reject(v,b,BLOCK_TX_FULL);
        i=b->count;if(d->read(d->context,s,1,p)||d->write(d->context,payload(v,t->bank,i),1,p)||save(v,d,t->bank,i,s,crc(p,BLOCK_SIZE),ReadSector,1))return reject(v,b,BLOCK_TX_ERROR);}
    return 0;
}
int wal3_stage(unsigned slot,BlockDevice* d,const BlockTransaction* t,Sector first,uint32_t count,const uint8_t* data){
    Volume* v=&volumes[slot];Bank* b=owner(v,slot,t);if(!b||b->failed)return BLOCK_TX_ERROR;
    if(wal3_flush(slot,d))return reject(v,b,BLOCK_TX_RECOVERY);
    for(unsigned n=0;n<count;++n){Sector s=first+n;unsigned i,kind;int f=find(v,d,t->bank,s,&i,&kind);if(f<0)return reject(v,b,BLOCK_TX_ERROR);
        int r=claim(v,d,t->bank,s,1);if(r)return reject(v,b,r);if(!f){if(b->count==BLOCK_WAL2_MAX)return reject(v,b,BLOCK_TX_FULL);i=b->count;}
        const uint8_t* p=data+(size_t)n*BLOCK_SIZE;
        if(d->write(d->context,payload(v,t->bank,i),1,p)||save(v,d,t->bank,i,s,crc(p,BLOCK_SIZE),WriteSector,!f))return reject(v,b,BLOCK_TX_ERROR);}
    return 0;
}
int wal3_end(unsigned slot,BlockDevice* d,const BlockTransaction* t,int commit){
    Volume* v=&volumes[slot];Bank* b=owner(v,slot,t);if(!b)return BLOCK_TX_ERROR;
    if(!commit||b->failed){int failed=commit&&b->failed;clearBank(b);++v->stats.aborted;return failed?BLOCK_TX_ERROR:0;}
    unsigned writes=0;for(unsigned i=0;i<b->count;++i){uint8_t* e=entry(v,d,t->bank,i,0);if(!e)goto fault;writes+=get32(e+12)==WriteSector;}
    if(!writes){if(!b->implicit)++v->stats.explicitCommitted;clearBank(b);++v->stats.committed;return 0;}
    uint8_t p[BLOCK_SIZE]={0};uint32_t digest;
    if(verify(v,d,t->bank,&digest)||d->sync(d->context))goto fault;
    memcpy(p,recordMagic,8);put32(p+8,b->count);put32(p+12,digest);put64(p+16,v->limit);put32(p+24,t->bank);put32(p+28,crc(p,28));
    if(d->write(d->context,base(v,t->bank),1,p)||d->sync(d->context))goto fault;
    b->state=Pending;b->digest=digest;++v->stats.committed;if(!b->implicit)++v->stats.explicitCommitted;return 0;
fault:
    /* Outcome may be durable. Block adapter must force mount recovery. */
    clearBank(b);return BLOCK_TX_RECOVERY;
}
void wal3_stats(BlockTransactionStats* out){
    memset(out,0,sizeof *out);for(unsigned s=0;s<BLOCK_SLOTS;++s){Volume* v=&volumes[s];out->begun+=v->stats.begun;out->committed+=v->stats.committed;out->explicitCommitted+=v->stats.explicitCommitted;out->aborted+=v->stats.aborted;out->conflicts+=v->stats.conflicts;out->full+=v->stats.full;if(v->stats.peak>out->peak)out->peak=v->stats.peak;
        for(unsigned i=0;i<BLOCK_WAL3_BANKS;++i){out->active+=v->banks[i].state==Preparing;out->pending+=v->banks[i].state==Pending;}}
}
