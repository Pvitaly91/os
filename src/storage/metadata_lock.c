#include "storage/metadata_lock.h"
#include "storage/block.h"

static MetadataLease* owners[BLOCK_SLOTS];
static MetadataLockStats stats;
static uint32_t (*enter)(void);
static void (*leave)(uint32_t);
static uint32_t guard(void){return enter?enter():0;}
static void unguard(uint32_t flags){if(leave)leave(flags);}
void metadata_lock_init(uint32_t (*lock)(void),void (*unlock)(uint32_t)){
    /* Called only during initialization, before concurrency is enabled. */
    if(lock&&unlock){enter=lock;leave=unlock;}
}
int metadata_lock_try(unsigned volume,uint32_t shared,uint32_t exclusive,MetadataLease* lease){
    const uint32_t flags=guard(), mask=shared|exclusive;
    int result=-1;
    if(!lease||volume>=BLOCK_SLOTS||!mask||(mask&~META_ALL)||(shared&exclusive)||lease->held){
        ++stats.invalid;goto done;
    }
    for(MetadataLease* p=owners[volume];p;p=p->next){
        if((exclusive&(p->shared|p->exclusive))||(shared&p->exclusive)){
            ++stats.conflicts;result=0;goto done;
        }
    }
    lease->volume=volume;lease->shared=shared;lease->exclusive=exclusive;
    lease->held=1;lease->next=owners[volume];owners[volume]=lease;
    ++stats.acquired;if(++stats.active>stats.peak)stats.peak=stats.active;
    for(unsigned i=0;i<6;++i)if(mask&(1u<<i))++stats.classAcquired[i];
    result=1;
done:
    unguard(flags);return result;
}
int metadata_lock_release(MetadataLease* lease){
    const uint32_t flags=guard();int result=-1;
    if(lease&&lease->held&&lease->volume<BLOCK_SLOTS){
        MetadataLease** p=&owners[lease->volume];
        while(*p&&*p!=lease)p=&(*p)->next;
        if(*p==lease){
            *p=lease->next;lease->held=0;lease->next=0;
            lease->shared=lease->exclusive=0;--stats.active;result=0;
        }
    }
    if(result)++stats.invalid;
    unguard(flags);return result;
}
void metadata_lock_stats(MetadataLockStats* out){
    if(!out)return;
    const uint32_t flags=guard();*out=stats;unguard(flags);
}
