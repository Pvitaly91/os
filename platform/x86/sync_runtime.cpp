#include "core/hal.hpp"
#include "sync_runtime.hpp"
#include "core/sync.hpp"
#include "task_runtime.hpp"
#include "physical.hpp"
#include "interrupts.hpp"
#include "machine.h"

inline void* operator new(size_t,void* p) noexcept { return p; }
namespace os::x86 {
namespace {
using namespace user;
sync::Table* objects;
uint32_t lastHandle;
// UP: serialize queue changes, scheduler state and timeout checks.
// A blocked task saves IF=0 on its own stack, not a global lock.
class Guard {
    uint32_t flags;
public:
    Guard() {
        uint32_t saved;
        __asm { pushfd
                cli
                pop saved }
        flags=saved;
    }
    ~Guard() { if (flags&0x200) { __asm sti } }
};
sync::Object* find(uint32_t h) { return objects?objects->find(h):nullptr; }
bool collect() {
    if (!objects || objects->size()) return true;
    auto* old=objects;
    if (!release(old,memory::Owner::Kernel)) return false;
    objects=nullptr; return true;
}
}
uint32_t syncCreate(const SyncCreateRequest& r) {
    Guard guard;
    if (!sync::valid(r)) return BadArgument;
    if (userStopping()) return Interrupted;
    if (lastHandle==0x7fffffffu) return Unavailable;
    if (!objects) {
        auto* p=allocate(sizeof(sync::Table),memory::Owner::Kernel);
        if (!p) return Unavailable;
        objects=new (p) sync::Table{};
    }
    if (objects->size()==SyncSlots) return Busy;
    const auto h=++lastHandle;
    const auto rc=objects->insert(h,currentTask(),r);
    if (rc!=Ok) { collect(); return rc; }
    return h;
}
uint32_t syncGrant(const SyncGrantRequest& r) {
    Guard guard;
    auto* o=find(r.handle);
    if (!o) return NoPeer;
    if (o->creator!=currentTask()) return Denied;
    if (userStopping()) return Interrupted;
    if (r.rights>SyncAll) return BadArgument;
    if (r.rights && !userTarget(r.task,Sync)) return NoPeer;
    return o->grant(currentTask(),r.task,r.rights);
}
uint32_t syncWait(const SyncWaitRequest& r) {
    Guard guard;
    if (userStopping()) return Interrupted;
    auto* o=find(r.handle);
    if (!o) return NoPeer;
    const auto rc=o->acquire(currentTask(),r.timeout,hal::ticks());
    // Completion is in the sleeping task, not the object. Closing the
    // object while asleep can free the entire registry.
    if (rc==sync::Queued) return waitSync();
    return rc;
}
uint32_t syncSignal(const SyncSignalRequest& r) {
    Guard guard;
    auto* o=find(r.handle);
    if (!o) return NoPeer;
    o->expire(hal::ticks(),wakeSync);
    return o->signal(currentTask(),r.count,wakeSync);
}
uint32_t syncReset(uint32_t h) {
    Guard guard;
    auto* o=find(h);
    return o?o->reset(currentTask()):NoPeer;
}
uint32_t syncClose(uint32_t h) {
    Guard guard;
    auto* o=find(h);
    if (!o) return NoPeer;
    if (o->creator!=currentTask()) return Denied;
    o->close(wakeSync);
    return collect()?Ok:Unavailable;
}
uint32_t syncInfo(uint32_t h,SyncRecord& out) {
    Guard guard;
    auto* o=find(h);
    if (!o) return NoPeer;
    const auto rights=o->rights(currentTask());
    if (!rights) return Denied;
    out={o->kind,o->creator,o->value,o->maximum,o->holder,o->count,rights,o->abandoned};
    return Ok;
}
// Called with IF already clear, only for tasks in WaitingSync.
void syncPoll(uint32_t id,uint32_t now,bool stopping) {
    if (!objects) return;
    for (unsigned i=0;i<SyncSlots;++i) if (auto* o=objects->at(i)) {
        const auto n=o->index(id);
        if (n==o->count) continue;
        if (stopping) wakeSync(o->remove(n),Interrupted);
        else if (!o->queue[n].forever && task::due(now,o->queue[n].deadline))
            wakeSync(o->remove(n),Timeout);
        return;
    }
}
bool syncDetach(uint32_t id) {
    Guard guard;
    if (!objects) return true;
    for (unsigned i=0;i<SyncSlots;++i) if (auto* o=objects->at(i)) {
        const auto n=o->index(id);if(n<o->count)o->remove(n);
        o->expire(hal::ticks(),wakeSync);
        o->detach(id,wakeSync);
    }
    return collect();
}
bool syncIdle() {
    logNumber("SYNC EXIT objects=",objects?objects->size():0);
    logNumber(" waiters=",objects?objects->waiting():0);
    logNumber(" held=",objects?objects->held():0); serial("\r\n");
    return !objects;
}
}
