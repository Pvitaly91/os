#include "storage/block_io.h"
#include <string.h>

typedef struct {
    BlockIoRequest *head,*tail,*active;
} Queue;
static Queue queues[BLOCK_IO_DOMAINS];
static BlockIoStats stats;
static BlockIoHooks hooks;
static uint32_t lock(void){return hooks.lock?hooks.lock():0;}
static void unlock(uint32_t f){if(hooks.unlock)hooks.unlock(f);}
void block_io_init(const BlockIoHooks* h){
    /* Initialization only, before any concurrent submission. */
    if(h&&h->lock&&h->unlock)hooks=*h;
}
int block_io_submit(BlockIoRequest* r,unsigned domain,BlockDevice* d,BlockIoOp op,
                    Sector first,uint32_t count,uint8_t* input,const uint8_t* output){
    if(!r||domain>=BLOCK_IO_DOMAINS||!d||d->sector_size!=BLOCK_SIZE||!d->status||
       (op!=BLOCK_IO_READ&&op!=BLOCK_IO_WRITE&&op!=BLOCK_IO_FLUSH))return -1;
    if(op==BLOCK_IO_FLUSH){
        if(!d->sync||first||count||input||output)return -1;
    }else if(!count||count>UINT32_MAX/BLOCK_SIZE||first>=d->sectors||count>d->sectors-first||
             (op==BLOCK_IO_READ?(!d->read||!input||output):(!d->write||!output||input)))return -1;
    const uint32_t f=lock();
    if(r->state!=BLOCK_IO_IDLE){unlock(f);return -1;}
    Queue* q=&queues[domain];
    r->next=0;r->device=d;r->first=first;r->count=count;r->input=input;r->output=output;
    r->domain=domain;r->op=op;r->result=-1;r->state=BLOCK_IO_QUEUED;
    if(q->tail)q->tail->next=r;else q->head=r;
    q->tail=r;++stats.submitted;
    if(++stats.queued>stats.peakQueued)stats.peakQueued=stats.queued;
    unlock(f);return 0;
}
BlockIoState block_io_poll(const BlockIoRequest* r){
    const uint32_t f=lock();BlockIoState state=r?r->state:BLOCK_IO_IDLE;unlock(f);return state;
}
static BlockIoRequest* claim(unsigned domain){
    if(domain>=BLOCK_IO_DOMAINS)return 0;
    uint32_t f=lock();Queue* q=&queues[domain];BlockIoRequest* r=q->head;
    if(q->active||!r){unlock(f);return 0;}
    q->head=r->next;if(!q->head)q->tail=0;r->next=0;
    q->active=r;r->state=BLOCK_IO_ACTIVE;--stats.queued;
    if(++stats.active>stats.peakActive)stats.peakActive=stats.active;
    if(r->op==BLOCK_IO_READ)++stats.reads;else if(r->op==BLOCK_IO_WRITE)++stats.writes;else ++stats.flushes;
    unlock(f);return r;
}
static void run(void* ctx){
    BlockIoRequest* r=ctx;
    /* No queue lock across DMA, polling, filesystem code or scheduler waits. */
    BlockDevice* d=r->device;int rc=-1;const unsigned flags=d->status(d->context);
    if(!(flags&BLOCK_OFFLINE)){
        if(r->op==BLOCK_IO_READ)rc=d->read(d->context,r->first,r->count,r->input);
        else if(r->op==BLOCK_IO_WRITE){if(!(flags&BLOCK_READ_ONLY))rc=d->write(d->context,r->first,r->count,r->output);}
        else rc=d->sync(d->context);
    }
    const uint32_t f=lock();queues[r->domain].active=0;--stats.active;++stats.completed;if(rc)++stats.failed;
    r->result=rc;r->state=BLOCK_IO_DONE;unlock(f);
}
int block_io_service(unsigned domain){
    BlockIoRequest* r=claim(domain);
    if(!r)return 0;
    run(r);return 1;
}
int block_io_cancel(BlockIoRequest* r){
    if(!r)return -1;const uint32_t f=lock();
    if(r->state!=BLOCK_IO_QUEUED){unlock(f);return -1;}
    Queue* q=&queues[r->domain];BlockIoRequest *p=q->head,*prev=0;
    while(p&&p!=r){prev=p;p=p->next;}
    if(!p){unlock(f);return -1;}
    if(prev)prev->next=r->next;else q->head=r->next;
    if(q->tail==r)q->tail=prev;
    r->next=0;r->state=BLOCK_IO_CANCELLED;--stats.queued;++stats.cancelled;
    unlock(f);return 0;
}
int block_io_reap(BlockIoRequest* r,int* result){
    if(!r||!result)return -1;const uint32_t f=lock();
    if(r->state!=BLOCK_IO_DONE&&r->state!=BLOCK_IO_CANCELLED){unlock(f);return -1;}
    *result=r->result;memset(r,0,sizeof *r);unlock(f);return 0;
}
void block_io_stats(BlockIoStats* out){if(out){const uint32_t f=lock();*out=stats;unlock(f);}}
int block_io_execute(unsigned domain,int remote,BlockDevice* d,BlockIoOp op,
                     Sector first,uint32_t count,uint8_t* in,const uint8_t* out){
    BlockIoRequest r={0};int result;
    if(block_io_submit(&r,domain,d,op,first,count,in,out))return -1;
    while(block_io_reap(&r,&result)){
        BlockIoRequest* next=claim(domain);
        /* Small sector operations use the existing cooperative path. Avoid
           AP stack allocation for every WAL map/payload sector. */
        if(next==&r&&remote&&hooks.dispatch&&(op==BLOCK_IO_FLUSH||count>=32)&&
           hooks.dispatch(domain,run,next)){
            const uint32_t f=lock();++stats.dispatched;unlock(f);
        }else if(next)run(next);
        else{
            const uint32_t f=lock();++stats.waits;unlock(f);
            if(hooks.wait)hooks.wait(1);
        }
    }
    return result;
}
