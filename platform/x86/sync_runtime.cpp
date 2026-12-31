#include "core/hal.hpp"
#include "sync_runtime.hpp"
#include "core/sync.hpp"
#include "task_runtime.hpp"
#include "physical.hpp"
#include "interrupts.hpp"
#include "smp_lock.hpp"
#include "smp_runtime.hpp"
#include "machine.h"

inline void* operator new(size_t,void* p) noexcept { return p; }
namespace os::x86 {
namespace {
using namespace user;
sync::Table* objects;
SpinLock registryLock,objectLocks[SyncSlots];
uint32_t lastHandle;
struct WaitRecord {uint32_t owner,handle,deadline;bool forever;volatile uint32_t result;};
WaitRecord waits[app::MaxTasks]{};
volatile uint32_t activeLeases,peakLeases,completedLeases;
uint32_t add(volatile uint32_t& counter,int32_t delta){
    auto* p=const_cast<uint32_t*>(&counter);uint32_t previous;
    __asm {mov ecx,p
        mov eax,delta
        lock xadd [ecx],eax
        mov previous,eax}
    return previous+delta;
}
void enterLease(){
    const auto n=add(activeLeases,1);
    auto* p=const_cast<uint32_t*>(&peakLeases);uint32_t old=peakLeases;
    while(old<n){
        uint32_t observed;
        __asm {mov ecx,p
            mov eax,old
            mov edx,n
            lock cmpxchg [ecx],edx
            mov observed,eax}
        if(observed==old)break;
        old=observed;
    }
}
class Guard {
    uint32_t flags;
public:
    Guard():flags(saveInterrupts()){}
    ~Guard(){restoreInterrupts(flags);}
};
// Registry protects object identity and lifetime only. Always take registry
// before slot; never acquire registry from a slot or enter the scheduler
// under either lock. AP syscalls must not block on BSP-owned locks.
class RegistryGuard {
    bool active,held=false,restore=false;
    uint32_t flags=0;
public:
    explicit RegistryGuard(bool remote):active(remote||smpCanSchedule()){
        if(!active){held=true;return;}
        if(remote)held=registryLock.tryLock();
        else{flags=saveInterrupts();restore=true;registryLock.lock();held=true;}
    }
    ~RegistryGuard(){drop();if(restore)restoreInterrupts(flags);}
    explicit operator bool()const{return held;}
    bool locking()const{return active;}
    void drop(){if(held&&active)registryLock.unlock();held=false;}
};
sync::Object* find(uint32_t h){return objects?objects->find(h):nullptr;}
class ObjectLease {
    RegistryGuard registry;
    SpinLock* lock=nullptr;
    bool ready=false,measured=false;
public:
    sync::Object* object=nullptr;
    ObjectLease(bool remote,uint32_t h,bool track=true):registry(remote){
        if(!registry)return;
        object=find(h);
        if(object&&registry.locking()){
            auto* l=&objectLocks[objects->slot(*object)];
            if(remote?!l->tryLock():(l->lock(),false))return;
            lock=l;
        }
        registry.drop();ready=true;
        if(lock&&track){enterLease();measured=true;}
    }
    ~ObjectLease(){
        if(measured){add(completedLeases,1);add(activeLeases,-1);}
        if(lock)lock->unlock();
    }
    explicit operator bool()const{return ready;}
};
bool collect(){
    if(!objects||objects->size())return true;
    auto* old=objects;
    if(!release(old,memory::Owner::Kernel))return false;
    objects=nullptr;return true;
}
// The scheduler owns the wait record's identity; publication happens under
// the object's lock before it is dropped. Completion stores the result last.
// AP never touches the task table and never accesses a record after publishing.
bool complete(const sync::Waiter& w,uint32_t rc){
    if(!w.ticket||w.ticket>app::MaxTasks)return false;
    auto& record=waits[w.ticket-1];
    if(record.owner!=w.task||record.result!=sync::Queued)return false;
    atomicExchange(record.result,rc);return true;
}
void publish(const sync::Waiter& w,uint32_t rc){complete(w,rc);}
uint32_t infoLocked(const sync::Object* o,uint32_t owner,SyncRecord& out){
    if(!o)return NoPeer;
    const auto rights=o->rights(owner);
    if(!rights)return Denied;
    out={o->kind,o->creator,o->value,o->maximum,o->holder,o->count,rights,o->abandoned};
    return Ok;
}
}
uint32_t syncCreate(const SyncCreateRequest& r){
    Guard guard;
    RegistryGuard registry(false);
    if(!sync::valid(r))return BadArgument;
    if(userStopping())return Interrupted;
    if(lastHandle==0x7fffffffu)return Unavailable;
    if(!objects){
        auto* p=allocate(sizeof(sync::Table),memory::Owner::Kernel);
        if(!p)return Unavailable;
        objects=new (p) sync::Table{};
    }
    if(objects->size()==SyncSlots)return Busy;
    const auto h=++lastHandle;
    const auto rc=objects->insert(h,currentTask(),r);
    if(rc!=Ok){collect();return rc;}
    return h;
}
uint32_t syncGrant(const SyncGrantRequest& r){
    Guard guard;
    ObjectLease lease(false,r.handle);
    auto* o=lease.object;
    if(!o)return NoPeer;
    if(o->creator!=currentTask())return Denied;
    if(userStopping())return Interrupted;
    if(r.rights>SyncAll)return BadArgument;
    if(r.rights&&!userTarget(r.task,Sync))return NoPeer;
    return o->grant(currentTask(),r.task,r.rights);
}
uint32_t syncWait(const SyncWaitRequest& r){
    Guard guard; // IF remains clear until task has suspended; AP completion is safe before suspension.
    if(userStopping())return Interrupted;
    const auto slot=currentTaskSlot();
    if(slot>=app::MaxTasks)return Denied;
    uint32_t rc;
    {
        ObjectLease lease(false,r.handle);
        if(!lease.object)return NoPeer;
        const auto now=hal::ticks(),owner=currentTask();
        rc=lease.object->acquire(owner,r.timeout,now,slot+1);
        if(rc==sync::Queued)waits[slot]={owner,r.handle,now+r.timeout,r.timeout==SyncForever,sync::Queued};
    }
    // No scheduler lock or object lease survives suspension. The scheduler
    // checks the completion even if the AP signalled before waitSync().
    if(rc==sync::Queued)return waitSync();
    return rc;
}
uint32_t syncSignal(const SyncSignalRequest& r){
    Guard guard;ObjectLease lease(false,r.handle);
    auto* o=lease.object;if(!o)return NoPeer;
    o->expire(hal::ticks(),publish);
    return o->signal(currentTask(),r.count,publish);
}
uint32_t syncReset(uint32_t h){
    Guard guard;ObjectLease lease(false,h);
    return lease.object?lease.object->reset(currentTask()):NoPeer;
}
uint32_t syncClose(uint32_t h){
    Guard guard;RegistryGuard registry(false);
    auto* o=find(h);if(!o)return NoPeer;
    {
        IrqSpinGuard lock(objectLocks[objects->slot(*o)],registry.locking());
        if(o->creator!=currentTask())return Denied;
        o->close(publish);
    }
    return collect()?Ok:Unavailable;
}
uint32_t syncInfo(uint32_t h,SyncRecord& out){
    Guard guard;ObjectLease lease(false,h);
    return infoLocked(lease.object,currentTask(),out);
}
void syncPoll(unsigned slot,uint32_t id,uint32_t now,bool stopping){
    if(slot>=app::MaxTasks)return;
    auto& w=waits[slot];if(w.owner!=id)return;
    if(w.result==sync::Queued){
        if(!stopping&&(w.forever||!task::due(now,w.deadline)))return;
        ObjectLease lease(false,w.handle,false);
        // Completion and timeout/cancellation are arbitrated by the same
        // object lock, so exactly one outcome consumes the FIFO entry.
        if(w.result==sync::Queued&&lease.object){
            auto& o=*lease.object;const auto n=o.index(id);
            if(n<o.count)publish(o.remove(n),stopping?Interrupted:Timeout);
        }
    }
    const auto result=w.result;
    if(result!=sync::Queued){w={};wakeSync(slot,id,result);}
}
bool syncDetach(unsigned slot,uint32_t id){
    Guard guard;RegistryGuard registry(false);
    if(objects)for(unsigned i=0;i<SyncSlots;++i)if(auto* o=objects->at(i)){
        IrqSpinGuard lock(objectLocks[i],registry.locking());
        const auto n=o->index(id);if(n<o->count)o->remove(n);
        o->expire(hal::ticks(),publish);o->detach(id,publish);
    }
    // All object leases which could publish for this task have now finished.
    if(slot<app::MaxTasks&&waits[slot].owner==id)waits[slot]={};
    return collect();
}
bool syncIdle(){
    Guard guard;RegistryGuard registry(false);
    unsigned pending=0,total=0,held=0;
    for(const auto& w:waits)if(w.owner)++pending;
    if(objects)for(unsigned i=0;i<SyncSlots;++i)if(auto* o=objects->at(i)){
        IrqSpinGuard lock(objectLocks[i],registry.locking());total+=o->count;held+=o->holder?1:0;
    }
    logNumber("SYNC EXIT objects=",objects?objects->size():0);
    logNumber(" waiters=",total);logNumber(" held=",held);serial("\r\n");
    logNumber("SYNC CONCURRENT leases=",completedLeases);logNumber(" peak=",peakLeases);
    logNumber(" active=",activeLeases);logNumber(" pending=",pending);serial("\r\n");
    return !objects&&!pending&&!activeLeases;
}
bool syncTryWait(uint32_t owner,const SyncWaitRequest& r,uint32_t& result){
    ObjectLease lease(true,r.handle);
    if(!lease)return false;
    // Preserve the BSP validation order (identity, rights, then timeout).
    const uint32_t probe=r.timeout!=SyncForever&&r.timeout>0x7fffffffu?r.timeout:0;
    result=lease.object?lease.object->acquire(owner,probe,0):NoPeer;
    // A ready timed wait is fully local; only actual suspension is brokered.
    return result!=Timeout||!r.timeout;
}
bool syncTrySignal(uint32_t owner,const SyncSignalRequest& r,uint32_t& result,uint32_t& delivered){
    delivered=0;
    {
        ObjectLease lease(true,r.handle);
        if(!lease)return false;
        auto* o=lease.object;if(!o){result=NoPeer;return true;}
        const auto wake=[&](const sync::Waiter& w,uint32_t rc){if(complete(w,rc))++delivered;};
        o->expire(hal::ticks(),wake);result=o->signal(owner,r.count,wake);
    }
    // Interrupt only after the object lease has been released. A PIT tick
    // also polls the published completion if the notification is delayed.
    if(delivered)smpNotifySync();
    return true;
}
bool syncTryReset(uint32_t owner,uint32_t h,uint32_t& result){
    ObjectLease lease(true,h);if(!lease)return false;
    result=lease.object?lease.object->reset(owner):NoPeer;return true;
}
bool syncTryInfo(uint32_t owner,uint32_t h,SyncRecord& out,uint32_t& result){
    ObjectLease lease(true,h);if(!lease)return false;
    result=infoLocked(lease.object,owner,out);return true;
}
}
