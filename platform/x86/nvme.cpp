#include "nvme.hpp"
#include "physical.hpp"
#include "machine.h"
#include "core/hal_clock.h"
#include "smp_lock.hpp"
#include <string.h>
extern "C" void _ReadWriteBarrier();
#pragma intrinsic(_ReadWriteBarrier)
extern "C" void storage_checkpoint(int);
namespace os::x86::nvme {
namespace {
constexpr unsigned Page=4096,DmaBytes=3*Page,DataOffset=2*Page,MaxIoQueues=2,MaxCommands=4;
struct Submission {uint32_t dw[16];};
struct Completion {uint32_t result,reserved;uint16_t sqHead,sqId,cid,status;};
static_assert(sizeof(Submission)==64&&sizeof(Completion)==16,"NVMe queue ABI");
struct Queue {Submission* sq;volatile Completion* cq;unsigned id,depth,tail,head,phase;uint16_t nextCid;};
struct Command {uint16_t cid,status;bool done;};
struct IoQueue {
    Queue ring;SpinLock lock;uint8_t* dma;unsigned limit,issued,remaining,peak,irqCompleted,completed;
    Command commands[MaxCommands];
};
struct Controller;
struct Namespace {Namespace* next;Controller* host;uint32_t id;unsigned queue;bool readOnly;BlockDevice disk;};
struct Controller {
    Controller* next;Namespace* disks;uint32_t owner;volatile uint32_t* reg;
    uint8_t* dma;unsigned stride,maxSectors;uint64_t readyTimeout;
    Queue admin;IoQueue io[MaxIoQueues];unsigned queues,assigned;
    volatile bool active,failed,quarantined;bool busy,irq;
};
Controller* hosts=nullptr;
uint32_t phys(const void* p){return reinterpret_cast<uint32_t>(p);}
uint32_t get32(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
uint64_t get64(const uint8_t* p){return uint64_t(get32(p))|(uint64_t(get32(p+4))<<32);}
struct Deadline {
    uint32_t prev=hal_clock_now();uint64_t elapsed=0;unsigned stagnant=0;
    bool wait(uint64_t limit){
        const auto now=hal_clock_now();elapsed+=uint32_t(now-prev);
        if(now==prev){if(++stagnant>=4096)return false;}else stagnant=0;
        prev=now;if(elapsed>=limit)return false;
        storage_checkpoint(1);return true;
    }
};
bool waitReg(Controller& h,unsigned reg,uint32_t mask,uint32_t value,uint64_t timeout,bool rejectFatal){
    Deadline d;
    for(unsigned i=0;;++i){
        if(h.quarantined)return false;
        const auto v=h.reg[reg/4];
        if(v==UINT32_MAX||(rejectFatal&&(v&2)))return false;
        if((v&mask)==value)return true;
        if(!(i&255)&&!d.wait(timeout))return false;
    }
}
void fail(Controller& h){h.active=false;h.failed=true;}
void queueInit(Queue& q,uint8_t* sq,uint8_t* cq,unsigned id,unsigned depth){
    q={};q.sq=reinterpret_cast<Submission*>(sq);q.cq=reinterpret_cast<volatile Completion*>(cq);
    q.id=id;q.depth=depth;q.phase=1;
}
void ring(Controller& h,unsigned index,unsigned value){h.reg[(0x1000+index*h.stride)/4]=value;}
// Bootstrap/admin queue: strictly serialized, polling only.
bool submit(Controller& h,Queue& q,Submission& s,uint32_t* result=nullptr){
    if(h.failed||h.quarantined||h.busy)return false;
    h.busy=true;
    const uint16_t cid=++q.nextCid;s.dw[0]=(s.dw[0]&0xffff)|(uint32_t(cid)<<16);
    q.sq[q.tail]=s;q.tail=(q.tail+1)%q.depth;
    _ReadWriteBarrier();ring(h,2*q.id,q.tail);
    Deadline d;bool completed=false;
    auto& c=q.cq[q.head];
    for(unsigned i=0;;++i){
        if(h.quarantined||h.reg[0x1c/4]&2)break;
        if((c.status&1)==q.phase){completed=true;break;}
        if(!(i&255)&&!d.wait(1000000000ull))break;
    }
    _ReadWriteBarrier();
    if(!completed||c.cid!=cid||c.sqId!=q.id||c.sqHead!=q.tail){
        fail(h);h.busy=false;serial("NVME QUEUE TIMEOUT OR INVALID COMPLETION\r\n");return false;
    }
    const uint16_t status=c.status;
    if(result)*result=c.result;
    if(++q.head==q.depth){q.head=0;q.phase^=1;}
    ring(h,2*q.id+1,q.head);h.busy=false;
    if(status&0x0ffe){logNumber("NVME COMMAND ERROR status=",status>>1);serial("\r\n");return false;}
    return true;
}
void dataPointers(Controller& h,Submission& s,unsigned bytes){
    if(!bytes)return;
    s.dw[6]=phys(h.dma+DataOffset);
    if(bytes>Page)s.dw[8]=phys(h.dma+DataOffset+Page);
}
bool admin(Controller& h,uint8_t op,uint32_t nsid,uint32_t cdw10,uint32_t cdw11,unsigned bytes){
    Submission s{};s.dw[0]=op;s.dw[1]=nsid;s.dw[10]=cdw10;s.dw[11]=cdw11;
    dataPointers(h,s,bytes);return submit(h,h.admin,s);
}
bool identify(Controller& h,uint32_t nsid,unsigned cns){
    memset(h.dma+DataOffset,0,Page);
    return admin(h,6,nsid,cns,0,Page);
}
uint8_t* buffer(IoQueue& q,unsigned i){return q.dma+(2+2*i)*Page;}
// CQ head/phase and CID validation belong to the queue, not to the current
// caller. IRQ and polling use the same consumer; never copy payload in IRQ.
void collect(Controller& h,IoQueue& io,bool irq){
    if(!io.remaining||h.failed||h.quarantined)return;
    auto& q=io.ring;bool advanced=false;
    while(io.remaining&&(q.cq[q.head].status&1)==q.phase){
        _ReadWriteBarrier();const auto& c=q.cq[q.head];
        unsigned i=0;while(i<io.issued&&(io.commands[i].cid!=c.cid||io.commands[i].done))++i;
        if(i==io.issued||c.sqId!=q.id||c.sqHead>=q.depth){fail(h);return;}
        io.commands[i].status=c.status;io.commands[i].done=true;--io.remaining;++io.completed;
        if(irq)++io.irqCompleted;
        if(++q.head==q.depth){q.head=0;q.phase^=1;}advanced=true;
    }
    if(advanced)ring(h,2*q.id+1,q.head);
}
bool batch(Controller& h,IoQueue& io,Submission* entries,unsigned count){
    auto& q=io.ring;
    {
        IrqSpinGuard guard(io.lock,true);
        if(h.failed||h.quarantined||io.remaining||!count||count>io.limit)return false;
        io.issued=io.remaining=count;if(count>io.peak)io.peak=count;
        for(unsigned i=0;i<count;++i){
            auto& s=entries[i];const uint16_t cid=++q.nextCid;
            io.commands[i]={cid,0,false};s.dw[0]=(s.dw[0]&0xffff)|(uint32_t(cid)<<16);
            q.sq[q.tail]=s;if(++q.tail==q.depth)q.tail=0;
        }
        _ReadWriteBarrier();ring(h,2*q.id,q.tail);
    }
    Deadline deadline;
    for(unsigned i=0;;++i){
        {
            IrqSpinGuard guard(io.lock,true);
            if(h.failed||h.quarantined||h.reg[0x1c/4]&2)break;
            collect(h,io,false);
            if(h.failed)break;
            if(!io.remaining){
                for(unsigned n=0;n<count;++n)if(io.commands[n].status&0x0ffe)return false;
                return true;
            }
        }
        if(!(i&255)&&!deadline.wait(1000000000ull))break;
    }
    fail(h);serial("NVME QUEUE TIMEOUT OR INVALID COMPLETION\r\n");return false;
}
int init(BlockDevice* d){auto& n=*static_cast<Namespace*>(d->context);return n.host->active?0:-1;}
unsigned status(void* ctx){
    const auto& n=*static_cast<Namespace*>(ctx);
    return (n.host->active?0u:BLOCK_OFFLINE)|(n.readOnly?BLOCK_READ_ONLY:0u);
}
int transfer(Namespace& n,Sector first,uint32_t count,uint8_t* in,const uint8_t* out){
    auto& h=*n.host;
    if(!h.active||!count||first>=n.disk.sectors||count>n.disk.sectors-first||(!in&&!out)||(out&&n.readOnly))return -1;
    auto& io=h.io[n.queue];
    while(count){
        if(!h.active)return -1;
        Submission entries[MaxCommands]{};unsigned chunks[MaxCommands]{},used=0,bytes=0;
        Sector lba=first;uint32_t left=count;
        while(left&&used<io.limit){
            const unsigned chunk=left>h.maxSectors?h.maxSectors:left;
            auto* data=buffer(io,used);auto& s=entries[used];
            if(out)memcpy(data,out+bytes,chunk*512);
            s.dw[0]=out?1:2;s.dw[1]=n.id;s.dw[10]=uint32_t(lba);s.dw[11]=uint32_t(lba>>32);s.dw[12]=chunk-1;
            s.dw[6]=phys(data);if(chunk*512>Page)s.dw[8]=phys(data+Page);
            chunks[used++]=chunk;bytes+=chunk*512;left-=chunk;lba+=chunk;
        }
        if(!batch(h,io,entries,used))return -1;
        if(in){for(unsigned i=0;i<used;++i){memcpy(in,buffer(io,i),chunks[i]*512);in+=chunks[i]*512;}}
        else out+=bytes;
        first=lba;count=left;storage_checkpoint(0);
    }
    return 0;
}
int read(void* c,Sector first,uint32_t count,uint8_t* data){return transfer(*static_cast<Namespace*>(c),first,count,data,nullptr);}
int write(void* c,Sector first,uint32_t count,const uint8_t* data){return transfer(*static_cast<Namespace*>(c),first,count,nullptr,data);}
int sync(void* c){
    auto& n=*static_cast<Namespace*>(c);auto& h=*n.host;
    if(!h.active)return -1;
    if(n.readOnly)return 0;
    Submission s{};s.dw[1]=n.id;return batch(h,h.io[n.queue],&s,1)?0:-1;
}
bool addNamespace(Controller& h,uint32_t nsid){
    if(!identify(h,nsid,0))return false;
    const auto* b=h.dma+DataOffset;
    const Sector sectors=get64(b),capacity=get64(b+8);
    const unsigned fmt=b[26]&15;
    const auto* f=b+128+fmt*4;
    // Reject extended LBA formats, metadata, and enabled protection information.
    if(!sectors||!capacity||capacity>sectors||(b[26]&0x60)||fmt>b[25]||f[0]||f[1]||f[2]!=9||(b[29]&7)){
        logNumber("NVME UNSUPPORTED NAMESPACE id=",nsid);serial("\r\n");return true;
    }
    auto* n=static_cast<Namespace*>(allocate(sizeof(Namespace),memory::Owner::Kernel));if(!n)return false;
    *n={};n->host=&h;n->id=nsid;n->queue=h.assigned++%h.queues;n->readOnly=(b[99]&1)!=0;
    n->disk={n,512,sectors,init,status,read,write,sync};
    n->next=h.disks;h.disks=n;
    logNumber("NVME NAMESPACE id=",nsid);logNumber(" sectorsLow=",uint32_t(sectors));serial("\r\n");return true;
}
}
bool start(uint32_t owner,uint32_t base,uint32_t bytes,Claim claim,Enable enable){
    auto* h=static_cast<Controller*>(allocate(sizeof(Controller),memory::Owner::Kernel));if(!h)return false;
    *h={};h->next=hosts;hosts=h;h->owner=owner;h->reg=reinterpret_cast<volatile uint32_t*>(base);
    const uint32_t cap=h->reg[0],high=h->reg[1],version=h->reg[2];
    const unsigned depth=(cap&0xffff)>=15?16:(cap&0xffff)+1;
    h->stride=4u<<(high&15);
    h->readyTimeout=uint64_t((cap>>24)?cap>>24:1)*50000000ull;
    if(depth<2||!(high&(1u<<5))||((high>>16)&15)!=0||bytes<0x1000+3*h->stride+4||!(version>>16))return false;
    // Reset firmware queues before replacing any DMA address.
    h->reg[0x14/4]&=~1u;
    if(!waitReg(*h,0x1c,1,0,h->readyTimeout,false))return false;
    h->reg[0x0c/4]=UINT32_MAX; // mask all legacy/MSI interrupts
    h->dma=static_cast<uint8_t*>(allocate(DmaBytes,memory::Owner::Kernel));if(!h->dma)return false;
    if(!claim(owner,0,phys(h->dma),DmaBytes)){release(h->dma,memory::Owner::Kernel);h->dma=nullptr;return false;}
    queueInit(h->admin,h->dma,h->dma+Page,0,depth);
    h->reg[0x24/4]=(depth-1)|((depth-1)<<16);
    h->reg[0x28/4]=phys(h->dma);h->reg[0x2c/4]=0;
    h->reg[0x30/4]=phys(h->dma+Page);h->reg[0x34/4]=0;
    // Enable PCI DMA only after the firmware controller is stopped and all queue addresses are owned.
    if(!enable(owner))return false;
    h->reg[0x14/4]=(6u<<16)|(4u<<20)|1;
    if(!waitReg(*h,0x1c,1,1,h->readyTimeout,true)||!identify(*h,0,1))return false;
    const uint32_t nn=get32(h->dma+DataOffset+516);
    h->maxSectors=16; // two pages; smallest nonzero MDTS is two 4KiB pages.
    if(!nn)return false;
    // Negotiate queue pairs and cap the policy by the mapped doorbells.
    const unsigned wanted=bytes>=0x1000+5*h->stride+4?MaxIoQueues:1;
    Submission feature{};feature.dw[0]=9;feature.dw[10]=7;feature.dw[11]=(wanted-1)|((wanted-1)<<16);
    uint32_t granted=0;if(!submit(*h,h->admin,feature,&granted))return false;
    unsigned queues=(granted&0xffff)+1;if(queues>(granted>>16)+1)queues=(granted>>16)+1;if(queues>wanted)queues=wanted;
    for(unsigned id=1;id<=queues;++id){
        auto& io=h->io[id-1];io.limit=depth-1<MaxCommands?depth-1:MaxCommands;
        while(io.limit){
            const unsigned size=(2+2*io.limit)*Page;
            auto* p=static_cast<uint8_t*>(allocate(size,memory::Owner::Kernel));
            if(p){if(claim(owner,id,phys(p),size)){io.dma=p;break;}release(p,memory::Owner::Kernel);}
            io.limit/=2;
        }
        if(!io.dma)break;
        queueInit(io.ring,io.dma,io.dma+Page,id,depth);
        Submission cq{};cq.dw[0]=5;cq.dw[6]=phys(io.dma+Page);cq.dw[10]=id|((depth-1)<<16);cq.dw[11]=3; // physically contiguous, vector 0 enabled
        if(!submit(*h,h->admin,cq))return false;
        Submission sq{};sq.dw[0]=1;sq.dw[6]=phys(io.dma);sq.dw[10]=id|((depth-1)<<16);sq.dw[11]=(id<<16)|1;
        if(!submit(*h,h->admin,sq))return false;
        ++h->queues;
        logNumber("NVME IO QUEUE id=",id);logNumber(" activeLimit=",io.limit);serial("\r\n");
    }
    if(!h->queues)return false;
    // Active namespace-list command with pagination; copy before reusing DMA.
    uint32_t last=0,seen=0;bool more=true;
    while(more&&seen<nn){
        if(!identify(*h,last,2))return false;
        uint32_t ids[1024];memcpy(ids,h->dma+DataOffset,Page);
        for(unsigned i=0;i<1024;++i){
            const uint32_t id=ids[i];
            if(!id){more=false;break;}
            if(id<=last||id==UINT32_MAX||seen==nn)return false;
            last=id;++seen;if(!addNamespace(*h,id))return false;
        }
    }
    h->active=true;return true;
}
bool ready(uint32_t owner){for(auto* h=hosts;h;h=h->next)if(h->owner==owner)return h->active;return false;}
Namespace* nth(unsigned n){
    Namespace* best=nullptr;uint64_t last=0;
    do{best=nullptr;uint64_t key=UINT64_MAX;
        for(auto* h=hosts;h;h=h->next)for(auto* p=h->disks;p;p=p->next){
            const uint64_t k=(uint64_t(h->owner)<<32)|p->id;if(k>last&&k<key){best=p;key=k;}
        }
        if(!best)return nullptr;last=key;
    }while(n--);return best;
}
unsigned count(){unsigned n=0;for(auto* h=hosts;h;h=h->next)for(auto* p=h->disks;p;p=p->next)++n;return n;}
BlockDevice* device(unsigned i){auto* n=nth(i);return n?&n->disk:nullptr;}
bool identity(unsigned i,uint32_t& owner,uint32_t& nsid){auto* n=nth(i);if(!n)return false;owner=n->host->owner;nsid=n->id;return true;}
bool queueIdentity(unsigned i,uint32_t& owner,unsigned& queue){auto* n=nth(i);if(!n)return false;owner=n->host->owner;queue=n->queue;return true;}
void enableIrq(uint32_t owner){for(auto* h=hosts;h;h=h->next)if(h->owner==owner&&h->active){h->irq=true;h->reg[0x10/4]=1;}}
void interrupt(){for(auto* h=hosts;h;h=h->next)if(h->irq&&!h->quarantined&&!h->failed)
    for(unsigned i=0;i<h->queues;++i){auto& q=h->io[i];TrySpinGuard guard(q.lock);if(guard)collect(*h,q,true);}}
bool quarantine(uint32_t owner){for(auto* h=hosts;h;h=h->next)if(h->owner==owner){h->irq=false;fail(*h);h->quarantined=true;return true;}return false;}
bool stopAll(Disable disable){
    while(hosts){auto* h=hosts;
        if(h->quarantined){serial("NVME QUARANTINED; DMA RETAINED\r\n");return false;}
        h->irq=false;h->reg[0x0c/4]=UINT32_MAX;
        if(h->active&&!h->failed){
            h->reg[0x14/4]=(h->reg[0x14/4]&~(3u<<14))|(1u<<14);
            if(!waitReg(*h,0x1c,3u<<2,2u<<2,h->readyTimeout,false))serial("NVME NORMAL SHUTDOWN TIMEOUT\r\n");
        }
        h->reg[0x14/4]&=~1u;
        const bool stopped=waitReg(*h,0x1c,1,0,h->readyTimeout,false);
        if(!disable(h->owner)){serial("NVME DMA STOP FAILED\r\n");return false;}
        if(!stopped)serial("NVME RESET TIMEOUT; PCI DMA DISABLED\r\n");
        while(h->disks){auto* n=h->disks;h->disks=n->next;release(n,memory::Owner::Kernel);}
        for(auto& q:h->io)if(q.dma){logNumber("NVME QUEUE EXIT id=",q.ring.id);logNumber(" peak=",q.peak);
            logNumber(" completed=",q.completed);logNumber(" irq=",q.irqCompleted);logNumber(" active=",q.remaining);serial("\r\n");release(q.dma,memory::Owner::Kernel);}
        if(h->dma)release(h->dma,memory::Owner::Kernel);
        hosts=h->next;release(h,memory::Owner::Kernel);
    }
    serial("NVME SHUTDOWN OK\r\n");return true;
}
}
