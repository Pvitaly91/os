#pragma once
#include "core/tasks.hpp"
#include "core/user_calls.hpp"

namespace os::sync {
using namespace user;
constexpr uint32_t Queued=1; // internal only; never returned to Ring 3
struct Grant { uint32_t task,rights; };
struct Waiter { uint32_t task,deadline; bool forever; unsigned ticket; };
inline bool valid(const SyncCreateRequest& r) {
    if (r.kind==Mutex) return r.initial<=1 && r.maximum==1;
    if (r.kind==AutoEvent || r.kind==ManualEvent) return r.initial<=1 && r.maximum==1;
    return r.kind==Semaphore && r.maximum && r.maximum<=SyncMaxCount && r.initial<=r.maximum;
}
struct Object {
    uint32_t handle,creator,kind,value,maximum,holder;
    bool abandoned;
    unsigned count;
    Grant grants[app::MaxTasks];
    Waiter queue[app::MaxTasks];
    uint32_t rights(uint32_t id) const {
        if (id && id==creator) return SyncAll;
        for (const auto& g:grants) if (id && g.task==id) return g.rights;
        return 0;
    }
    unsigned index(uint32_t id) const {
        for (unsigned i=0;i<count;++i) if (queue[i].task==id) return i;
        return count;
    }
    uint32_t grant(uint32_t caller,uint32_t target,uint32_t flags) {
        if (caller!=creator) return Denied;
        if (!target || target==creator || flags>SyncAll) return BadArgument;
        Grant* found=nullptr; Grant* empty=nullptr;
        for (auto& g:grants) {
            if (g.task==target) found=&g;
            if (!g.task && !empty) empty=&g;
        }
        if (found && found->rights==flags) return Ok;
        if (holder==target || index(target)<count) return Busy;
        if (!flags) { if (!found) return NoPeer; *found={}; return Ok; }
        if (!found) found=empty;
        if (!found) return Busy;
        *found={target,flags}; return Ok;
    }
    uint32_t acquire(uint32_t id,uint32_t timeout,uint32_t now,unsigned ticket=0) {
        if (!(rights(id)&SyncWaitRight)) return Denied;
        if (timeout!=SyncForever && timeout>0x7fffffffu) return BadArgument;
        if (kind==Mutex && holder==id) return Busy; // nonrecursive
        if (value) {
            if (kind==Mutex) {
                value=0; holder=id;
                if (abandoned) { abandoned=false; return Abandoned; }
            } else if (kind!=ManualEvent) --value;
            return Ok;
        }
        if (!timeout) return Timeout;
        if (count==app::MaxTasks || index(id)<count) return Busy;
        queue[count++]={id,now+timeout,timeout==SyncForever,ticket};
        return Queued;
    }
    Waiter remove(unsigned i) {
        const auto waiter=queue[i];
        for (;i+1<count;++i) queue[i]=queue[i+1];
        queue[--count]={};
        return waiter;
    }
    template<class Wake> void expire(uint32_t now,Wake wake) {
        for (unsigned i=0;i<count;) {
            const auto& w=queue[i];
            if (!w.forever && task::due(now,w.deadline)) wake(remove(i),Timeout);
            else ++i;
        }
    }
    template<class Wake> void handoff(bool lost,Wake wake) {
        holder=0; value=1; abandoned=lost;
        if (count) {
            const auto w=remove(0); holder=w.task; value=0; abandoned=false;
            wake(w,lost?Abandoned:Ok);
        }
    }
    template<class Wake> uint32_t signal(uint32_t id,uint32_t n,Wake wake) {
        if (kind==Mutex) {
            if (holder!=id) return Denied;
            if (n!=1) return BadArgument;
            handoff(false,wake); return Ok;
        }
        if (!(rights(id)&SyncSignalRight)) return Denied;
        if (!n || (kind==Semaphore ? n>maximum-value : n!=1)) return BadArgument;
        if (kind==Semaphore) {
            // Assign the permit now, not when the waiting task runs again.
            while (n && count) { --n; wake(remove(0),Ok); }
            value+=n;
        } else if (kind==ManualEvent) {
            value=1;
            while (count) wake(remove(0),Ok);
        } else if (count) wake(remove(0),Ok);
        else value=1; // repeated Set never accumulates
        return Ok;
    }
    uint32_t reset(uint32_t id) {
        if (!(rights(id)&SyncSignalRight)) return Denied;
        if (kind!=AutoEvent && kind!=ManualEvent) return BadArgument;
        value=0; return Ok;
    }
    template<class Wake> void close(Wake wake) {
        while (count) wake(remove(0),NoPeer);
        *this={};
    }
    template<class Wake> void detach(uint32_t id,Wake wake) {
        if (creator==id) { close(wake); return; }
        const unsigned i=index(id);
        if (i<count) remove(i);
        for (auto& g:grants) if (g.task==id) g={};
        if (holder==id) handoff(true,wake);
    }
};
class Table {
    Object objects[SyncSlots]{};
public:
    Object* at(unsigned i) { return i<SyncSlots && objects[i].handle ? &objects[i] : nullptr; }
    Object* find(uint32_t h) {
        for (auto& o:objects) if (h && o.handle==h) return &o;
        return nullptr;
    }
    uint32_t insert(uint32_t handle,uint32_t creator,const SyncCreateRequest& r) {
        if (!handle || handle>=0x80000000u || !creator || !valid(r) || find(handle)) return BadArgument;
        for (auto& o:objects) if (!o.handle) {
            o={}; o.handle=handle; o.creator=creator; o.kind=r.kind; o.maximum=r.maximum;
            o.value=r.kind==Mutex?1-r.initial:r.initial;
            if (r.kind==Mutex && r.initial) o.holder=creator;
            return Ok;
        }
        return Busy;
    }
    unsigned slot(const Object& o) const {return unsigned(&o-objects);}
    unsigned size() const { unsigned n=0; for (const auto& o:objects) if (o.handle) ++n; return n; }
    unsigned waiting() const { unsigned n=0; for (const auto& o:objects) n+=o.count; return n; }
    unsigned held() const { unsigned n=0; for (const auto& o:objects) if (o.holder) ++n; return n; }
};
static_assert(sizeof(Table)<=65536,"bounded synchronization registry");
}
