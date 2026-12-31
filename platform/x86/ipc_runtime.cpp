#include "core/hal.hpp"
#include "ipc_runtime.hpp"
#include "window_runtime.hpp"
#include "core/ipc.hpp"
#include "core/tasks.hpp"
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
using Box=ipc::Table::Box;
ipc::Table* mailboxes;
SpinLock registryLock;
// Slot locks outlive the table. A slot is not recycled until its previous
// lease has released the lock. Endpoint IDs/names are registry-protected;
// FIFO and RPC reservations are protected by their respective slot locks.
SpinLock queueLocks[ipc::Table::Slots]{};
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
    auto* p=const_cast<uint32_t*>(&peakLeases);
    uint32_t old=peakLeases;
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
void leaveLease(){add(completedLeases,1);add(activeLeases,-1);}
// BSP may wait only for bounded metadata/queue operations. AP callers use
// try-lock exclusively and never call the scheduler while holding a lock.
// IRQ state survives dropping the registry lock until the last queue unlock.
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
    RegistryGuard(const RegistryGuard&)=delete;
    RegistryGuard& operator=(const RegistryGuard&)=delete;
};
class QueueLease {
    RegistryGuard registry;
    SpinLock *first=nullptr,*second=nullptr;
    bool ready=false,measured=false;
public:
    Box *source=nullptr,*target=nullptr;
    QueueLease(bool remote,uint32_t from,uint32_t to,bool track=true):registry(remote){
        if(!registry)return;
        if(mailboxes){source=mailboxes->box(from);target=mailboxes->box(to);}
        if(!source||!target){ready=true;registry.drop();return;}
        if(registry.locking()){
            const auto a=mailboxes->slot(*source),b=mailboxes->slot(*target);
            auto* l=&queueLocks[a<b?a:b];
            if(remote?!l->tryLock():(l->lock(),false))return;
            first=l;
            if(a!=b){
                l=&queueLocks[a<b?b:a];
                if(remote?!l->tryLock():(l->lock(),false))return;
                second=l;
            }
        }
        // Both endpoints pinned, no registry lock during message copies.
        registry.drop();ready=true;
        if(track&&registry.locking()){enterLease();measured=true;}
    }
    ~QueueLease(){
        if(measured)leaveLease();
        if(second)second->unlock();
        if(first)first->unlock();
    }
    explicit operator bool()const{return ready;}
    bool present()const{return source&&target;}
    QueueLease(const QueueLease&)=delete;
    QueueLease& operator=(const QueueLease&)=delete;
};
bool sendLocked(bool remote,uint32_t owner,const IpcSendRequest& r,const void* data,bool reply,uint32_t& result,bool& wake){
    wake=false;
    if(r.bytes>IpcPayload||(r.bytes&&!data)){result=BadArgument;return true;}
    QueueLease lease(remote,owner,r.destination);
    if(!lease)return false;
    if(!lease.present()){result=NoPeer;return true;}
    auto& target=*lease.target;
    result=reply?target.replyFrom(owner,r.type,r.token,data,r.bytes):target.enqueue(owner,r.type,r.token,data,r.bytes);
    // Normal FIFO data must not spuriously wake a reserved-RPC waiter.
    wake=result==Ok&&(reply||!target.rpcPeer);
    return true;
}
bool receiveLocked(bool remote,uint32_t owner,IpcMessage& message,uint32_t& result){
    QueueLease lease(remote,owner,owner);
    if(!lease)return false;
    result=lease.present()?lease.source->pop(message):NoPeer;return true;
}
uint32_t closeLocked(uint32_t owner){
    RegistryGuard guard(false);
    auto* b=mailboxes?mailboxes->box(owner):nullptr;
    if(!b)return NoPeer;
    {
        IrqSpinGuard lock(queueLocks[mailboxes->slot(*b)],guard.locking());
        *b={};
    }
    // Serialize endpoint retirement with outstanding calls. A newly opened
    // endpoint with the same PID cannot inherit an old RPC reservation.
    for(unsigned i=0;i<ipc::Table::Slots;++i)if(auto* other=mailboxes->at(i)){
        IrqSpinGuard lock(queueLocks[i],guard.locking());
        other->peerClosed(owner);
    }
    if(mailboxes->size())return Ok;
    auto* old=mailboxes;mailboxes=nullptr;
    return release(old,memory::Owner::Kernel)?Ok:Unavailable;
}
}
uint32_t ipcOpen(const char* name) {
    if(userStopping())return Interrupted;
    if(name&&!ipc::Table::validName(name))return BadArgument;
    RegistryGuard guard(false);
    if(!mailboxes){
        auto* p=allocate(sizeof(ipc::Table),memory::Owner::Kernel);
        if(!p)return Unavailable;
        mailboxes=new (p) ipc::Table{};
    }
    return mailboxes->open(currentTask(),name);
}
uint32_t ipcFind(const char* name) {
    if(!ipc::Table::validName(name))return BadArgument;
    RegistryGuard guard(false);
    return mailboxes?mailboxes->find(name):NoPeer;
}
uint32_t ipcSend(const IpcSendRequest& r,const void* data) {
    if(userStopping())return Interrupted;
    uint32_t result=Unavailable;bool wake=false;
    sendLocked(false,currentTask(),r,data,false,result,wake);
    if(wake)wakeIpc(r.destination);
    return result;
}
uint32_t ipcReceive(IpcMessage& message,uint32_t timeout) {
    const auto owner=currentTask();
    const bool forever=timeout==IpcForever;
    if(!forever&&timeout>0x7fffffffu)return BadArgument;
    const auto deadline=hal::ticks()+timeout;
    for(;;){
        if(userStopping())return Interrupted;
        uint32_t result=Unavailable;
        receiveLocked(false,owner,message,result);
        if(result!=Empty||!timeout)return result;
        if(!forever&&task::due(hal::ticks(),deadline))return Timeout;
        // Scheduler checks ipcPending after publishing WaitingIpc, closing
        // the wake-before-suspend race without an AP touching task state.
        if(!waitIpc(deadline,forever))return Interrupted;
    }
}
uint32_t ipcCall(const IpcCallRequest& r,const void* data,IpcMessage& message) {
    const bool forever=r.timeout==IpcForever;
    if(!r.timeout||(!forever&&r.timeout>0x7fffffffu))return BadArgument;
    if(userStopping())return Interrupted;
    const auto owner=currentTask();
    if(!ipc::Table::validCall(owner,r))return BadArgument;
    bool wake=false;
    {
        QueueLease lease(false,owner,r.destination);
        if(!lease.present())return NoPeer;
        const auto started=lease.source->begin(*lease.target,r,data);
        if(started!=Ok)return started;
        wake=!lease.target->rpcPeer;
    }
    if(wake)wakeIpc(r.destination);
    const auto deadline=hal::ticks()+r.timeout;
    uint32_t result=Interrupted;
    for(;;){
        if(userStopping())break;
        {
            QueueLease lease(false,owner,owner);
            if(!lease.present())return NoPeer;
            result=lease.source->result(message);
            if(result!=Empty)return result;
            if(!forever&&task::due(hal::ticks(),deadline)){
                // Cancel while holding the same queue lock as reply; no
                // late reply can become a FIFO message or next RPC result.
                lease.source->cancelRpc();return Timeout;
            }
        }
        if(!waitIpc(deadline,forever)){result=Interrupted;break;}
    }
    {QueueLease lease(false,owner,owner);if(lease.present())lease.source->cancelRpc();}
    return Interrupted;
}
uint32_t ipcReply(const IpcSendRequest& r,const void* data) {
    if(userStopping())return Interrupted;
    uint32_t result=Unavailable;bool wake=false;
    sendLocked(false,currentTask(),r,data,true,result,wake);
    if(wake)wakeIpc(r.destination);
    return result;
}
bool ipcDetach(uint32_t owner) {
    const auto rc=closeLocked(owner);return rc==Ok||rc==NoPeer;
}
uint32_t ipcClose(){return closeLocked(currentTask());}
bool ipcPending(uint32_t owner) {
    {
        QueueLease lease(false,owner,owner,false);
        if(lease.present()){
            if(lease.source->rpcPeer)return lease.source->pending();
            if(lease.source->pending())return true;
        }
    }
    return windowPending(owner);
}
bool ipcIdle() {
    RegistryGuard guard(false);
    unsigned queued=0;
    if(mailboxes)for(unsigned i=0;i<ipc::Table::Slots;++i)if(auto* b=mailboxes->at(i)){
        IrqSpinGuard lock(queueLocks[i],guard.locking());
        queued+=b->count+(b->rpcReply.sender?1u:0u);
    }
    logNumber("IPC EXIT endpoints=",mailboxes?mailboxes->size():0);
    logNumber(" queued=",queued);serial("\r\n");
    logNumber("IPC CONCURRENT leases=",completedLeases);
    logNumber(" peak=",peakLeases);logNumber(" active=",activeLeases);serial("\r\n");
    return !mailboxes&&!activeLeases;
}
bool ipcTryFind(const char* name,uint32_t& result){
    if(!ipc::Table::validName(name)){result=BadArgument;return true;}
    RegistryGuard guard(true);if(!guard)return false;
    result=mailboxes?mailboxes->find(name):NoPeer;return true;
}
bool ipcTrySend(uint32_t owner,const IpcSendRequest& r,const void* data,bool reply,uint32_t& result){
    bool wake=false;
    // Only BSP changes task states. It polls ipcPending before dispatch
    // and on ticks, including closed RPC peers and AP-produced messages.
    return sendLocked(true,owner,r,data,reply,result,wake);
}
bool ipcTryReceive(uint32_t owner,IpcMessage& message,uint32_t timeout,uint32_t& result){
    if(timeout!=IpcForever&&timeout>0x7fffffffu){result=BadArgument;return true;}
    if(!receiveLocked(true,owner,message,result))return false;
    // An already queued message satisfies even a blocking receive locally.
    // Empty + wait transfers to BSP before any state change.
    return result!=Empty||!timeout;
}
}
