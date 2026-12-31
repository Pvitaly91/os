#include "smp_runtime.hpp"
#include "apic_runtime.hpp"
#include "power_runtime.hpp"
#include "boot_info.hpp"
#include "physical.hpp"
#include "virtual.hpp"
#include "task_runtime.hpp"
#include "interrupts.hpp"
#include "smp_lock.hpp"
#include "machine.h"
#include "core/user_calls.hpp"
#include "core/smp_syscall.hpp"
#include "core/hal_clock.h"
#include "core/fileops_protocol.hpp"
#include "core/preview.hpp"
#include "core/session.hpp"
#include "ipc_runtime.hpp"
#include "shared_runtime.hpp"
#include "sync_runtime.hpp"
#include <string.h>
extern "C" {
extern const uint8_t smp_trampoline_begin[],smp_trampoline_protected[],smp_trampoline_end[];
void smp_wake_entry(),smp_spurious_entry(),smp_fault_entry();
extern const uint32_t smp_ap_entries[256];
void smp_user_enter(os::x86::UserFrame*,uint32_t,uint32_t*);
void smp_enable_sse();
void smp_storage_enter(void*,void(*)(void*),void*);
__declspec(noreturn) void smp_park(volatile uint32_t*);
}
namespace os::x86 {
namespace {
constexpr unsigned WakeVector=0xf1, StackBytes=16*1024;
constexpr uint32_t Idle=0,Queued=1,Running=2,Done=3;
uint32_t exchange(volatile uint32_t& value,uint32_t next){return atomicExchange(value,next);}
struct RemoteJob {
    RemoteJob* next; // AP-local queue, protected by that core's queueLock
    RemoteJob* allNext; // BSP-only ownership list
    uint32_t owner,directory,fpMode,caps,resumeSp,faultAddress,elapsed,lastReleased;
    volatile uint32_t state;
    UserFrame frame;
    __declspec(align(16)) uint8_t fp[512];
};
static_assert(sizeof(RemoteJob)<=4096,"one optional physical page per remote context");
struct Core {
    uint32_t id,owner,seed,rounds,result;
    volatile uint32_t state,ready,stop,parked;
    uint32_t* stack;
    bool accepted,probe;
    SpinLock queueLock;
    RemoteJob *head,*tail,*activeJob;
    StorageWork* volatile storageJob;
    uint32_t storageJobs,cacheJobs;
    volatile uint32_t load;
    volatile uint32_t busyTicks;
    uint32_t busyRemainder,userRuns,userTimers,userCalls,userFaults,fastCalls,fastWork,maxLoad,fastStats;
    uint32_t fastIpc,fastShared,fastSync,fastMemory,fastFileWatch;
    uint32_t ipcSent,ipcReceived,ipcReplied,ipcReadyWait,ipcDeferred;
    uint32_t syncWaits,syncSignals,syncReadyWait,syncWakes,syncDeferred;
    uint32_t heapAlloc,heapFree,heapRejected,heapDeferred,heapStaleFaults;
    uint32_t sharedCreates,sharedMaps,sharedUnmaps,sharedCloses,sharedRevokes,sharedDeferred;
    uint64_t gdt[6];
    uint32_t tss[26];
};
static_assert(sizeof(Core)<=4096,"AP metadata within RAM budget");
Core* cores[256]{};
RemoteJob* jobs=nullptr; // only BSP publishes, collects and frees jobs
uint32_t detected=1,online=1,bsp=0,completed=0,remote=0,cursor=0,testCounter=0;
volatile uint32_t ipi=0,testHold=0,syncSent=0,syncReceived=0;
volatile uint32_t subsystemsStopping=0;
volatile uint32_t* local=nullptr;
uint32_t quantumCount=0,userSlices=0;
SpinLock statsLock{};
unsigned storageActive=0,storageActivePeak=0,cacheActive=0,cacheActivePeak=0;
SpinLock storageStatsLock{};
#pragma pack(push,1)
struct Gate{uint16_t low,selector;uint8_t zero,flags;uint16_t high;};
struct Descriptor{uint16_t limit;uint32_t base;};
#pragma pack(pop)
Gate apIdt[256]{};
uint32_t trampoline=0;
void gate(unsigned v,uint32_t a){apIdt[v]={uint16_t(a),8,0,uint8_t(v==0x80?0xee:0x8e),uint16_t(a>>16)};}
void saveFp(void* p,unsigned mode){
    if(mode==2){__asm {mov eax,p
        fxsave [eax]}}
    else if(mode==1){__asm {mov eax,p
        fnsave [eax]
        frstor [eax]}}
}
void restoreFp(void* p,unsigned mode){
    if(mode==2){__asm {mov eax,p
        fxrstor [eax]}}
    else if(mode==1){__asm {mov eax,p
        frstor [eax]}}
}
void accountAp(Core& c,uint32_t counts){
    if(!quantumCount)return;
    c.busyTicks+=counts/quantumCount;
    const uint32_t remainder=counts%quantumCount;
    if(c.busyRemainder>=quantumCount-remainder){
        ++c.busyTicks;c.busyRemainder-=quantumCount-remainder;
    }else c.busyRemainder+=remainder;
}
void userSetup(Core& c){
    c.gdt[1]=0x00cf9a000000ffffull;c.gdt[2]=0x00cf92000000ffffull;
    c.gdt[3]=0x00cffa000000ffffull;c.gdt[4]=0x00cff2000000ffffull;
    const uint32_t base=reinterpret_cast<uint32_t>(c.tss);
    c.gdt[5]=0x0000890000000067ull|(uint64_t(base&0xffffff)<<16)|(uint64_t(base>>24)<<56);
    c.tss[1]=reinterpret_cast<uint32_t>(c.stack)+StackBytes;c.tss[2]=0x10;
    c.tss[25]=104u<<16;
    Descriptor gdtr{47,reinterpret_cast<uint32_t>(c.gdt)};
    __asm {lgdt gdtr
        mov ax,28h
        ltr ax}
    // AP has separate control registers; enable only its advertised FPU features.
    uint32_t features=0;
    __asm {push ebx
        mov eax,1
        cpuid
        mov features,edx
        pop ebx}
    if(features&1){__asm {mov eax,cr0
        and eax,0fffffff3h
        or eax,22h
        mov cr0,eax
        fninit}}
    if((features&0x03000000)==0x03000000)smp_enable_sse();
}
// All sub-1 MiB pages are excluded from the allocator. Find a usable low page
// outside the BIOS loader, BDA and EBDA. Reject overlapping reserved ranges.
uint32_t lowPage(){
    const auto& m=bootMap();
    for(uint32_t a=0x10000;a<0x80000;a+=4096){bool usable=false,blocked=false;
        for(unsigned i=0;i<m.count;++i){const auto& e=m.entries[i];if(e.base>UINT64_MAX-e.length)continue;
            auto end=e.base+e.length;if(e.base>=uint64_t(a)+4096||end<=a)continue;
            if(e.type==1&&e.base<=a&&end>=uint64_t(a)+4096)usable=true;else if(e.type!=1)blocked=true;}
        if(usable&&!blocked)return a;
    }return 0;
}
void delay(uint32_t units){const auto start=hal_clock_now();while(uint32_t(hal_clock_now()-start)<units){__asm {rep nop}}}
bool waitIdle(){const auto start=hal_clock_now();while(local[0x300/4]&(1u<<12)){if(uint32_t(hal_clock_now()-start)>10000000u)return false;}return true;}
bool send(unsigned id,uint32_t value){
    if(!waitIdle())return false;local[0x310/4]=id<<24;local[0x300/4]=value;return waitIdle();
}
bool reset(unsigned id){if(!send(id,0xc500))return false;delay(1000000);return send(id,0x8500);}
bool waitValue(volatile uint32_t& v,uint32_t expected,uint32_t timeout){const auto start=hal_clock_now();while(v!=expected){if(uint32_t(hal_clock_now()-start)>timeout)return false;__asm {rep nop}}return true;}
__declspec(noreturn) void fatal(){serial("SMP FATAL unsafe AP shutdown\r\n");__asm {cli} for(;;){__asm {hlt}}}
void record(bool ap){statsLock.lock();++completed;if(ap)++remote;statsLock.unlock();}
void stressLock(){for(unsigned i=0;i<512;++i){statsLock.lock();++testCounter;statsLock.unlock();}}
void queue(Core& c,uint32_t owner,uint32_t seed,uint32_t rounds){c.probe=!owner&&testHold;c.owner=owner;c.seed=seed;c.rounds=rounds;exchange(c.state,Queued);send(c.id,WakeVector);}
void cleanup(Core& c){c.owner=0;exchange(c.state,Idle);}
RemoteJob* findJob(uint32_t owner){for(auto* j=jobs;j;j=j->allNext)if(j->owner==owner)return j;return nullptr;}
void releaseJob(RemoteJob* job){
    auto** link=&jobs;while(*link&&*link!=job)link=&(*link)->allNext;
    if(!*link||(job->state!=Done&&job->state!=Idle))fatal();
    *link=job->allNext;if(!release(job,memory::Owner::Kernel))fatal();
}
bool enqueue(Core& c,RemoteJob& j){
    c.queueLock.lock();
    const bool wake=!c.load;
    if(c.tail)c.tail->next=&j;else c.head=&j;
    c.tail=&j;++c.load;if(c.load>c.maxLoad)c.maxLoad=c.load;
    c.queueLock.unlock();return wake;
}
RemoteJob* dequeue(Core& c){
    c.queueLock.lock();auto* j=c.head;
    if(j){c.head=j->next;if(!c.head)c.tail=nullptr;j->next=nullptr;c.activeJob=j;exchange(j->state,Running);}
    c.queueLock.unlock();return j;
}
void finish(Core& c,RemoteJob& j){
    c.queueLock.lock();
    c.activeJob=nullptr;--c.load;
    // Publication is the final access to j on this CPU; BSP may free it.
    exchange(j.state,Done);c.queueLock.unlock();
}
template<class T> bool readUser(uint32_t address,T& r){
    if(!vm::userRange(address,sizeof r,false))return false;
    memcpy(&r,reinterpret_cast<const void*>(address),sizeof r);return true;
}
template<class T> bool writeUser(uint32_t address){return vm::userRange(address,sizeof(T),true);}
template<class T> void copyUser(uint32_t address,const T& r){memcpy(reinterpret_cast<void*>(address),&r,sizeof r);}
// Only bounded, explicit-owner operations may touch user memory on an AP.
// Any false return leaves subsystem state unchanged; BSP handles the call.
bool subsystemCall(Core& c,RemoteJob& j,UserFrame& f){
    using namespace user;
    if(subsystemsStopping)return false;
    const auto call=static_cast<Call>(f.eax);uint32_t result=BadAddress;
    if(!(j.caps&requiredCapability(call)))return false;
    switch(call){
    case Call::Allocate:
        if(!vm::tryAllocateRemote(reinterpret_cast<vm::Directory>(j.directory),f.ebx,j.owner,result)){++c.heapDeferred;return false;}
        if(result){++c.heapAlloc;j.lastReleased=0;}else ++c.heapRejected;
        break;
    case Call::Release:
        if(!vm::tryReleaseRemote(reinterpret_cast<vm::Directory>(j.directory),f.ebx,j.owner,result)){++c.heapDeferred;return false;}
        if(result){++c.heapFree;j.lastReleased=f.ebx;}else ++c.heapRejected;
        break;
    case Call::IpcFind:{
        char name[IpcNameBytes]{};bool terminated=false;
        for(unsigned i=0;i<sizeof name;++i){
            if(!vm::userRange(f.ebx+i,1,false))break;
            name[i]=*reinterpret_cast<const char*>(f.ebx+i);if(!name[i]){terminated=true;break;}
        }
        if(terminated&&!ipcTryFind(name,result)){++c.ipcDeferred;return false;}
        ++c.fastIpc;break;
    }
    case Call::IpcSend:case Call::IpcReply:{
        IpcSendRequest r{};
        if(readUser(f.ebx,r)){
            // The BSP broker also validates the program-specific IPC
            // permissions. Do not skip that policy on AP.
            if(r.type==fileops::RequestType || r.type==preview::RequestType){++c.ipcDeferred;return false;}
            if(r.bytes>IpcPayload)result=BadArgument;
            else if(!r.bytes||vm::userRange(r.buffer,r.bytes,false)){
                uint8_t data[IpcPayload]{};
                if(r.bytes)memcpy(data,reinterpret_cast<const void*>(r.buffer),r.bytes);
                if(!ipcTrySend(j.owner,r,data,call==Call::IpcReply,result)){++c.ipcDeferred;return false;}
                if(result==Ok){if(call==Call::IpcReply)++c.ipcReplied;else ++c.ipcSent;}
            }
        }
        ++c.fastIpc;break;
    }
    case Call::IpcReceive:{
        IpcReceiveRequest r{};
        if(readUser(f.ebx,r)&&writeUser<IpcMessage>(r.out)){
            IpcMessage message{};
            if(!ipcTryReceive(j.owner,message,r.timeout,result)){++c.ipcDeferred;return false;}
            if(result==Ok){copyUser(r.out,message);++c.ipcReceived;if(r.timeout)++c.ipcReadyWait;}
        }
        ++c.fastIpc;break;
    }
    case Call::IpcCall:case Call::IpcOpen:case Call::IpcClose:
        ++c.ipcDeferred;return false;
    case Call::SharedCreate:
        if(!sharedTryCreate(j.owner,f.ebx,result)){++c.sharedDeferred;return false;}
        if(result&&result<0x80000000u)++c.sharedCreates;
        ++c.fastShared;break;
    case Call::SharedMap:{
        SharedMapRequest r{};
        if(readUser(f.ebx,r)&&writeUser<SharedView>(r.out)){
            SharedView view{};
            if(!sharedTryMap(j.owner,reinterpret_cast<vm::Directory>(j.directory),r.handle,r.rights,view,result)){++c.sharedDeferred;return false;}
            if(result==Ok){copyUser(r.out,view);++c.sharedMaps;}
        }
        ++c.fastShared;break;
    }
    case Call::SharedUnmap:
        if(!sharedTryUnmap(j.owner,reinterpret_cast<vm::Directory>(j.directory),f.ebx,result)){++c.sharedDeferred;return false;}
        if(result==Ok)++c.sharedUnmaps;
        ++c.fastShared;break;
    case Call::SharedClose:
        if(!sharedTryClose(j.owner,reinterpret_cast<vm::Directory>(j.directory),f.ebx,result)){++c.sharedDeferred;return false;}
        if(result==Ok)++c.sharedCloses;
        ++c.fastShared;break;
    case Call::SharedGrant:{
        SharedGrantRequest r{};
        if(readUser(f.ebx,r)){
            if(!sharedTryRevoke(j.owner,r,result)){++c.sharedDeferred;return false;}
            if(result==Ok)++c.sharedRevokes;
        }
        ++c.fastShared;break;
    }
    case Call::SharedInfo:{
        SharedInfoRequest r{};
        if(readUser(f.ebx,r)&&writeUser<SharedRecord>(r.out)){
            SharedRecord record{};if(!sharedTryInfo(j.owner,r.handle,record,result))return false;
            if(result==Ok)copyUser(r.out,record);
        }
        ++c.fastShared;break;
    }
    case Call::SyncWait:{
        SyncWaitRequest r{};if(readUser(f.ebx,r)){
            if(!syncTryWait(j.owner,r,result)){++c.syncDeferred;return false;}
            ++c.syncWaits;if(r.timeout&&result==Ok)++c.syncReadyWait;
        }
        ++c.fastSync;break;
    }
    case Call::SyncSignal:{
        SyncSignalRequest r{};uint32_t delivered=0;if(readUser(f.ebx,r)){
            if(!syncTrySignal(j.owner,r,result,delivered)){++c.syncDeferred;return false;}
            ++c.syncSignals;c.syncWakes+=delivered;
        }
        ++c.fastSync;break;
    }
    case Call::SyncReset:
        if(!syncTryReset(j.owner,f.ebx,result)){++c.syncDeferred;return false;}
        ++c.fastSync;break;
    case Call::SyncInfo:{
        SyncInfoRequest r{};
        if(readUser(f.ebx,r)&&writeUser<SyncRecord>(r.out)){
            SyncRecord record{};if(!syncTryInfo(j.owner,r.handle,record,result)){++c.syncDeferred;return false;}
            if(result==Ok)copyUser(r.out,record);
        }
        ++c.fastSync;break;
    }
    case Call::MemoryDetails:{
        if(writeUser<MemoryDetails>(f.ebx)){
            MemoryDetails record{};memoryDetails(record);copyUser(f.ebx,record);result=Ok;
        }
        ++c.fastMemory;break;
    }
    case Call::FileWatch:{
        FileWatchRequest r{};
        if(readUser(f.ebx,r)&&writeUser<FileWatchResult>(r.out)){
            if(r.timeout)return false;
            if(!r.mask||(r.mask&~FileWatchDrives))result=BadArgument;
            else{
                FileWatchResult record{};if(!tryFileWatchSnapshot(r.since,r.mask,record))return false;
                copyUser(r.out,record);result=Ok;
            }
        }
        ++c.fastFileWatch;break;
    }
    default:return false;
    }
    f.eax=result;++c.fastCalls;return true;
}
// Its CR3 remains pinned until the trap and queue completion are published.
bool localCall(Core& c,RemoteJob& j,UserFrame& f){
    using namespace user;
    const auto call=static_cast<Call>(f.eax);
    uint32_t result=0;
    if(smp::localScalar(call,{j.owner,j.caps,timerTicks(),c.id},result)){
        f.eax=result;++c.fastCalls;return true;
    }
    if(!(j.caps&(PanelService|DisplayService|WmService))&&subsystemCall(c,j,f))return true;
    if(call==Call::Stats&&!(j.caps&(PanelService|DisplayService|WmService))){
        if(!vm::userRange(f.ebx,sizeof(MemoryStats),true))f.eax=0;
        else{
            MemoryStats snapshot{};appMemory.stats(&snapshot);
            memcpy(reinterpret_cast<void*>(f.ebx),&snapshot,sizeof snapshot);
            f.eax=1;++c.fastStats;
        }
        ++c.fastCalls;return true;
    }
    if(call!=Call::SmpCompute||(j.caps&(PanelService|DisplayService|WmService)))return false;
    if(!vm::userRange(f.ebx,sizeof(smp::Compute),true)){
        f.eax=BadAddress;++c.fastCalls;return true;
    }
    smp::Compute r{};memcpy(&r,reinterpret_cast<const void*>(f.ebx),sizeof r);
    if(!smp::valid(r.rounds)){f.eax=BadArgument;++c.fastCalls;return true;}
    // Longer computations use the existing asynchronous BSP broker.
    if(r.rounds>200000u)return false;
    r.result=smp::work(r.seed,r.rounds);r.cpu=c.id;
    memcpy(reinterpret_cast<void*>(f.ebx),&r,sizeof r);
    record(true);f.eax=Ok;++c.fastCalls;++c.fastWork;return true;
}
}
}
extern "C" uint32_t smp_trap(os::x86::UserFrame* frame){
    using namespace os::x86;
    const auto v=frame->vector;
    if(v==0xff)return 0;
    if(v==WakeVector||v==SmpTimerVector){local[0xb0/4]=0;if(v==WakeVector){__asm {lock inc ipi}}}
    if((frame->cs&3)!=3){
        if(v==WakeVector||v==SmpTimerVector)return 0;
        smp_park(&cores[local[0x20/4]>>24]->parked);
    }
    auto& c=*cores[local[0x20/4]>>24];
    auto* j=c.activeJob;
    if(!j||j->state!=Running||v==2||v==8||v==18)smp_park(&c.parked);
    if(v==0x80&&localCall(c,*j,*frame))return 0;
    const auto remaining=local[0x390/4];local[0x380/4]=0;
    j->elapsed=quantumCount-remaining;
    j->faultAddress=0;
    if(v==14){uint32_t address;__asm {mov eax,cr2
        mov address,eax}j->faultAddress=address;
        if(frame->error==4&&address==j->lastReleased&&address)++c.heapStaleFaults;}
    saveFp(j->fp,j->fpMode);
    j->frame=*frame;
    const auto directory=vm::kernel();
    __asm {mov eax,directory
        mov cr3,eax}
    return j->resumeSp;
}
extern "C" void smp_wake(){using namespace os::x86;local[0xb0/4]=0;__asm {lock inc ipi}}
extern "C" __declspec(noreturn) void smp_ap_main(os::x86::Core* c){
    using namespace os::x86;
    uint32_t apBase,apHigh;
    __asm {mov ecx,01bh
           rdmsr
           mov apBase,eax
           mov apHigh,edx}
    if(apHigh||(apBase&0x400)||((apBase&0xfffff000u)!=reinterpret_cast<uint32_t>(local)))smp_park(&c->parked);
    if(!(apBase&0x800)){apBase|=0x800;__asm {mov ecx,01bh
           mov eax,apBase
           xor edx,edx
           wrmsr}}
    if((local[0x20/4]>>24)!=c->id)smp_park(&c->parked);
    const unsigned entries=((local[0x30/4]>>16)&255)+1;
    constexpr unsigned regs[]={0x320,0x350,0x360,0x370,0x340,0x330,0x2f0};
    for(unsigned i=0;i<entries&&i<7;++i)local[regs[i]/4]=1u<<16;
    local[0x80/4]=0;local[0xf0/4]=0x1ff;
    userSetup(*c);
    exchange(c->ready,1);
    for(;;){
        __asm cli
        if(c->stop)smp_park(&c->parked);
        if(c->state==Queued){
            exchange(c->state,Running);
            __asm sti
            while(testHold){__asm {rep nop}}
            if(c->probe)stressLock();
            local[0x3e0/4]=3;local[0x320/4]=(1u<<16)|SmpTimerVector;local[0x380/4]=0xffffffffu;
            c->result=os::smp::work(c->seed,c->rounds);
            accountAp(*c,0xffffffffu-local[0x390/4]);local[0x380/4]=0;record(true);
            exchange(c->state,Done);
        }else if(auto* work=c->storageJob){
            // The AP uses the kernel directory, a separate supervisor stack,
            // and an already-reserved physical I/O domain. No user CR3 pin.
            local[0x3e0/4]=3;local[0x320/4]=(1u<<16)|SmpTimerVector;local[0x380/4]=0xffffffffu;
            const bool cached=work->domains==0;
            storageStatsLock.lock();if(cached){if(++cacheActive>cacheActivePeak)cacheActivePeak=cacheActive;}else if(++storageActive>storageActivePeak)storageActivePeak=storageActive;storageStatsLock.unlock();
            __asm sti
            smp_storage_enter(work->stackTop,work->run,work->context);
            __asm cli
            storageStatsLock.lock();if(cached)--cacheActive;else --storageActive;storageStatsLock.unlock();
            accountAp(*c,0xffffffffu-local[0x390/4]);local[0x380/4]=0;
            if(cached)++c->cacheJobs;else ++c->storageJobs;
            c->queueLock.lock();c->storageJob=nullptr;exchange(work->done,1);c->queueLock.unlock();
            send(bsp,SmpStorageWakeVector); // no access to work after completion
        }else if(auto* j=dequeue(*c)){
            restoreFp(j->fp,j->fpMode);
            local[0x3e0/4]=3;
            local[0x320/4]=SmpTimerVector;
            local[0x380/4]=quantumCount;
            smp_user_enter(&j->frame,j->directory,&j->resumeSp);
            accountAp(*c,j->elapsed);++c->userRuns;
            if(j->frame.vector==SmpTimerVector)++c->userTimers;
            else if(j->frame.vector==0x80)++c->userCalls;
            else if(j->frame.vector<32)++c->userFaults;
            finish(*c,*j);
        }else{__asm {sti
                     hlt}}
    }
}
namespace os::x86 {
namespace {
void prepare(Core& c){
    auto* p=reinterpret_cast<uint8_t*>(trampoline);
    *reinterpret_cast<Descriptor*>(p+0xf00)={23,trampoline+0xf40};
    *reinterpret_cast<uint32_t*>(p+0xf08)=trampoline+uint32_t(smp_trampoline_protected-smp_trampoline_begin);
    *reinterpret_cast<uint16_t*>(p+0xf0c)=8;
    *reinterpret_cast<uint32_t*>(p+0xf10)=reinterpret_cast<uint32_t>(c.stack)+StackBytes/2;
    *reinterpret_cast<Descriptor*>(p+0xf14)={sizeof(apIdt)-1,reinterpret_cast<uint32_t>(apIdt)};
    *reinterpret_cast<uint32_t*>(p+0xf20)=reinterpret_cast<uint32_t>(vm::kernel());
    *reinterpret_cast<uint32_t*>(p+0xf24)=reinterpret_cast<uint32_t>(&c);
    *reinterpret_cast<uint32_t*>(p+0xf28)=reinterpret_cast<uint32_t>(smp_ap_main);
    auto* g=reinterpret_cast<uint64_t*>(p+0xf40);g[0]=0;g[1]=0x00cf9a000000ffffull;g[2]=0x00cf92000000ffffull;
    exchange(c.ready,0);
}
void releaseCore(unsigned id){auto* c=cores[id];if(!c)return;
    if(!reset(id))fatal();delay(1000000);
    if(c->accepted)--online;
    if(c->stack[0]!=0x534d5053)fatal();
    release(c->stack,memory::Owner::Kernel);release(c,memory::Owner::Kernel);cores[id]=nullptr;
}
}
void startSmp(){
    if(!apicActive()){const auto& t=firmwareApic();if(t.valid)detected=t.cpuCount;logNumber("SMP READY detected=",detected);serial(" online=1 PIC\r\n");return;}
    detected=apicCpuCount();bsp=apicBspId();local=reinterpret_cast<volatile uint32_t*>(apicLocalAddress());
    if(detected>1){
        trampoline=lowPage();const auto bytes=uint32_t(smp_trampoline_end-smp_trampoline_begin);
        if(!trampoline||!bytes||bytes>=0xf00){serial("SMP unavailable: low bootstrap page\r\n");}
        else{
            auto* p=reinterpret_cast<void*>(trampoline);memset(p,0,4096);memcpy(p,smp_trampoline_begin,bytes);
            for(unsigned i=0;i<256;++i)gate(i,smp_ap_entries[i]);
            // Calibrate a one-shot APIC quantum against the BSP HAL clock.
            local[0x3e0/4]=3;local[0x320/4]=(1u<<16)|SmpTimerVector;
            local[0x380/4]=0xffffffffu;delay(1000000);
            quantumCount=0xffffffffu-local[0x390/4];local[0x380/4]=0;
            logNumber("SMP USER TIMER count=",quantumCount);serial("\r\n");
            const auto& t=firmwareApic();
            // Reserve at least 75% of available pages for application/kernel growth.
            uint32_t budget=physicalFreePages()/4;constexpr unsigned perAp=StackBytes/4096+1;
            for(unsigned id=0;id<256;++id){if(id==bsp||id==255||!t.cpuPresent[id])continue;
                if(budget<perAp){serial("SMP AP DEFERRED: RAM budget\r\n");break;}
                auto* c=static_cast<Core*>(allocate(sizeof(Core),memory::Owner::Kernel));if(!c)break;
                c->stack=static_cast<uint32_t*>(allocate(StackBytes,memory::Owner::Kernel));if(!c->stack){release(c,memory::Owner::Kernel);break;}
                c->stack[0]=0x534d5053;c->id=id;cores[id]=c;prepare(*c);
                bool ok=reset(id)&&send(id,0x600|(trampoline>>12));delay(20000);
                if(ok&&!c->ready)ok=send(id,0x600|(trampoline>>12));
                if(!ok||!waitValue(c->ready,1,50000000)){logNumber("SMP AP FAILED id=",id);serial("\r\n");releaseCore(id);continue;}
                c->accepted=true;budget-=perAp;++online;logNumber("SMP AP ONLINE id=",id);serial("\r\n");
            }
            // Barrier: all APs must enter their own work loop before release.
            testCounter=0;exchange(testHold,1);
            for(auto* c:cores)if(c&&c->accepted)queue(*c,0,c->id,200000);
            bool ok=true;for(auto* c:cores)if(c&&c->accepted)if(!waitValue(c->state,Running,50000000))ok=false;
            exchange(testHold,0);
            stressLock();volatile uint32_t bspResult=smp::work(bsp,200000);(void)bspResult;
            for(auto* c:cores)if(c&&c->accepted){
                if(!waitValue(c->state,Done,50000000)||c->result!=smp::work(c->id,200000))ok=false;else cleanup(*c);
            }
            if(testCounter!=online*512||remote!=online-1||ipi<online-1)ok=false;
            if(!ok){serial("SMP self-test failed; disabling APs\r\n");stopSmp();}
            else if(online>1){logNumber("SMP PARALLEL PASS workers=",online-1);logNumber(" lock=",testCounter);serial("\r\n");}
        }
    }
    logNumber("SMP READY detected=",detected);logNumber(" online=",online);logNumber(" bsp=",bsp);serial("\r\n");
}
void stopSmp(){
    if(local){
        smpQuiesce();
        if(jobs)fatal(); // task teardown must release every remote context first
        exchange(testHold,0);
        for(auto* c:cores)if(c){exchange(c->stop,1);send(c->id,WakeVector);}
        for(unsigned id=0;id<256;++id)if(auto* c=cores[id]){
            if(c->storageJob)fatal();
            if(!waitValue(c->parked,1,50000000))serial("SMP AP park timeout; INIT recovery\r\n");
            logNumber("SMP CPU id=",id);logNumber(" slices=",c->userRuns);logNumber(" timers=",c->userTimers);
            logNumber(" calls=",c->userCalls);logNumber(" faults=",c->userFaults);logNumber(" busyTicks=",c->busyTicks);serial("\r\n");
            logNumber("SMP KERNEL id=",id);logNumber(" local=",c->fastCalls);logNumber(" compute=",c->fastWork);
            logNumber(" maxQueue=",c->maxLoad);logNumber(" stats=",c->fastStats);serial("\r\n");
            logNumber("SMP SUBSYSTEMS id=",id);logNumber(" ipc=",c->fastIpc);logNumber(" shared=",c->fastShared);
            logNumber(" sync=",c->fastSync);logNumber(" memory=",c->fastMemory);logNumber(" fileWatch=",c->fastFileWatch);serial("\r\n");
            logNumber("SMP IPC id=",id);logNumber(" send=",c->ipcSent);logNumber(" receive=",c->ipcReceived);
            logNumber(" reply=",c->ipcReplied);logNumber(" readyWait=",c->ipcReadyWait);logNumber(" deferred=",c->ipcDeferred);serial("\r\n");
            logNumber("SMP STORAGE id=",id);logNumber(" jobs=",c->storageJobs);serial("\r\n");
            logNumber("SMP CACHE id=",id);logNumber(" jobs=",c->cacheJobs);serial("\r\n");
            logNumber("SMP SYNC id=",id);logNumber(" wait=",c->syncWaits);logNumber(" signal=",c->syncSignals);
            logNumber(" readyWait=",c->syncReadyWait);logNumber(" wake=",c->syncWakes);logNumber(" deferred=",c->syncDeferred);serial("\r\n");
            logNumber("SMP SHARED id=",id);logNumber(" create=",c->sharedCreates);logNumber(" map=",c->sharedMaps);
            logNumber(" unmap=",c->sharedUnmaps);logNumber(" close=",c->sharedCloses);logNumber(" revoke=",c->sharedRevokes);
            logNumber(" deferred=",c->sharedDeferred);serial("\r\n");
            logNumber("SMP VMM id=",id);logNumber(" alloc=",c->heapAlloc);logNumber(" free=",c->heapFree);
            logNumber(" rejected=",c->heapRejected);logNumber(" deferred=",c->heapDeferred);logNumber(" staleFaults=",c->heapStaleFaults);serial("\r\n");
            releaseCore(id);
        }
        if(trampoline){memset(reinterpret_cast<void*>(trampoline),0,4096);trampoline=0;}
        local=nullptr;
    }
    if(storageActive||cacheActive)fatal();
    logNumber("SMP CACHE ACTIVE peak=",cacheActivePeak);logNumber(" active=",cacheActive);serial("\r\n");
    logNumber("SMP STORAGE ACTIVE peak=",storageActivePeak);logNumber(" active=",storageActive);serial("\r\n");
    logNumber("SMP SYNC IPI sent=",syncSent);logNumber(" received=",syncReceived);serial("\r\n");
    logNumber("SMP EXIT online=",online);logNumber(" completed=",completed);logNumber(" remote=",remote);logNumber(" ipi=",ipi);serial("\r\n");
}
bool smpOnline(unsigned id){return id==bsp||(id<256&&cores[id]&&cores[id]->accepted);}
void smpNotifySync(){if(local&&send(bsp,SmpSyncWakeVector)){__asm {lock inc syncSent}}}
void smpSyncWake(){if(local){local[0xb0/4]=0;++syncReceived;}}
void smpStorageWake(){if(local)local[0xb0/4]=0;}
uint32_t smpStorageDomains(){
    if(!local)return 0;const auto id=local[0x20/4]>>24;
    if(id==bsp||!cores[id])return 0;
    auto* work=cores[id]->storageJob;return work?work->domains:0;
}
bool smpSubmitStorage(StorageWork& work){
    if(!smpCanSchedule()||subsystemsStopping)return false;
    for(unsigned n=1;n<=256;++n){auto* c=cores[(cursor+n)&255];if(!c||!c->accepted)continue;
        c->queueLock.lock();
        if(c->state!=Idle||c->load||c->storageJob){c->queueLock.unlock();continue;}
        work.done=0;c->storageJob=&work;cursor=c->id;c->queueLock.unlock();
        send(c->id,WakeVector);return true;
    }return false;
}
bool smpCanSchedule(){return online>1&&local&&quantumCount;}
void smpSubsystemStopping(bool stopping){exchange(subsystemsStopping,stopping?1u:0u);}
uint32_t smpBspId(){return bsp;}
smp::Info smpInfo(){uint32_t active=0;for(auto* c:cores)if(c&&c->accepted&&(c->load||c->storageJob||c->state==Queued||c->state==Running))++active;
    statsLock.lock();smp::Info r{detected,online,bsp,active,completed,remote,ipi};statsLock.unlock();return r;}
void smpCpuStats(smp::CpuStats& out){
    out={};uint32_t busy=0;schedulerCpuTicks(out.wallTicks,busy);
    out.rows[out.count++]={bsp,busy};
    for(auto* c:cores)if(c&&c->accepted)out.rows[out.count++]={c->id,c->busyTicks};
}
void smpQuiesce(uint32_t directory){
    if(online<=1||!jobs)return;
    // Remove matching pending jobs before an AP can enter their CR3. Then
    // interrupt any running job and wait for publication after CR3 eviction.
    // BSP is the sole producer, so no matching job can appear during this barrier.
    for(auto* c:cores)if(c&&c->accepted){
        c->queueLock.lock();
        RemoteJob* prev=nullptr;auto* j=c->head;
        while(j){
            auto* next=j->next;
            if(!directory||j->directory==directory){
                if(prev)prev->next=next;else c->head=next;
                if(c->tail==j)c->tail=prev;
                --c->load;j->next=nullptr;j->elapsed=0;j->frame.vector=SmpWakeVector;j->frame.error=0;
                exchange(j->state,Done);
            }else prev=j;
            j=next;
        }
        const bool running=c->activeJob&&(!directory||c->activeJob->directory==directory);
        c->queueLock.unlock();
        if(running)send(c->id,WakeVector);
    }
    for(auto* j=jobs;j;j=j->allNext)if((!directory||j->directory==directory)&&j->state!=Done&&j->state!=Idle)
        if(!waitValue(j->state,Done,100000000))fatal();
}
void smpAbandon(uint32_t owner){
    if(auto* j=findJob(owner)){if(j->state!=Idle&&j->state!=Done)smpQuiesce(j->directory);releaseJob(j);}
    for(auto* c:cores)if(c&&c->owner==owner){c->owner=0;if(c->state==Done)cleanup(*c);}
}
bool smpSubmitUser(uint32_t owner,UserFrame& frame,uint32_t directory,unsigned mode,uint32_t caps){
    if(!local||!quantumCount||!owner||(frame.cs&3)!=3)return false;
    if(online<=1||caps&(user::PanelService|user::DisplayService|user::WmService))return false;
    Core* selected=nullptr;uint32_t least=UINT32_MAX;
    // Least outstanding work, round-robin tie break. The queue is dynamic;
    // jobs are allocated only while a task has a suspended BSP continuation.
    for(unsigned n=1;n<=256;++n){
        auto* c=cores[(cursor+n)&255];if(!c||!c->accepted)continue;
        if(!c->owner&&c->state==Done)cleanup(*c);
        if(c->state!=Idle||c->storageJob)continue;
        const auto load=c->load;if(load<least){selected=c;least=load;if(!load)break;}
    }
    if(!selected)return false;
    auto* j=findJob(owner);
    if(j){if(j->state!=Idle)fatal();}
    else{
        j=static_cast<RemoteJob*>(allocate(sizeof(RemoteJob),memory::Owner::Kernel));
        if(!j)return false; // no new hard limit, graceful BSP fallback on RAM pressure
        j->owner=owner;j->allNext=jobs;jobs=j;
    }
    j->owner=owner;j->directory=directory;j->frame=frame;j->fpMode=mode;j->caps=caps;
    j->elapsed=0;j->faultAddress=0;j->lastReleased=0;j->next=nullptr;j->state=Queued;saveFp(j->fp,mode);
    cursor=selected->id;
    if(enqueue(*selected,*j))send(selected->id,WakeVector);
    if(!userSlices++){logNumber("SMP RING3 DISPATCH pid=",owner);logNumber(" apic=",selected->id);serial("\r\n");}
    return true;
}
bool smpUserDone(uint32_t owner){auto* j=findJob(owner);return j&&j->state==Done;}
bool smpCollectUser(uint32_t owner,UserFrame& frame,uint32_t& address,uint32_t& elapsed){
    auto* j=findJob(owner);if(!j||j->state!=Done)return false;
    frame=j->frame;address=j->faultAddress;
    elapsed=quantumCount?uint32_t(uint64_t(j->elapsed)*1000000/quantumCount):0;
    restoreFp(j->fp,j->fpMode);
    // Keep the task's supervisor-only save area across slices. Under memory
    // pressure release it instead; the next submission may fall back to BSP.
    if(physicalFreePages()<32)releaseJob(j);else exchange(j->state,Idle);
    return true;
}
uint32_t smpCompute(uint32_t owner,smp::Compute& request){
    if(!owner||!smp::valid(request.rounds))return user::BadArgument;
    Core* selected=nullptr;
    for(unsigned n=0;n<256;++n){cursor=(cursor+1)&255;auto* c=cores[cursor];if(!c||!c->accepted)continue;
        if(!c->owner&&c->state==Done)cleanup(*c);
        if(c->state==Idle&&!c->load&&!c->storageJob){selected=c;break;}}
    if(!selected){request.result=smp::work(request.seed,request.rounds);request.cpu=bsp;record(false);return user::Ok;}
    queue(*selected,owner,request.seed,request.rounds);
    for(unsigned n=0;n<200;++n){if(selected->state==Done){request.result=selected->result;request.cpu=selected->id;cleanup(*selected);return user::Ok;}
        if(!userSleep(1)){smpAbandon(owner);return user::Interrupted;}}
    smpAbandon(owner);return user::Timeout;
}
}
