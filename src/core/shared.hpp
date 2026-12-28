#pragma once
#include "core/task_api.hpp"
#include "core/user_calls.hpp"

namespace os::shared {
using namespace user;
inline bool access(uint32_t rights) { return rights==SharedRead || rights==SharedReadWrite; }
struct Grant {
    uint32_t task,rights,mapped;
};
struct Object {
    // physical is a stable supervisor buffer address: identity mapping or
    // a contiguous kernel virtual alias over scattered physical extents.
    uint32_t handle,owner,physical,bytes;
    bool privateSurface;
    Grant grants[app::MaxTasks];
    Grant* find(uint32_t id) {
        for (auto& g:grants) if (id && g.task==id) return &g;
        return nullptr;
    }
    const Grant* find(uint32_t id) const {
        for (const auto& g:grants) if (id && g.task==id) return &g;
        return nullptr;
    }
    uint32_t grant(uint32_t caller,uint32_t target,uint32_t rights) {
        if (privateSurface || !owner || caller!=owner) return Denied;
        if (!target || target==owner || (rights && !access(rights))) return BadArgument;
        auto* g=find(target);
        // No remote unmapping or permission downgrade underneath a sleeping
        // syscall. The receiver must unmap before the owner changes its grant.
        if (g && g->mapped && rights!=g->rights) return Busy;
        if (!rights) {
            if (!g) return NoPeer;
            *g={}; return Ok;
        }
        if (!g) for (auto& candidate:grants) if (!candidate.task) { g=&candidate; break; }
        if (!g) return Busy;
        g->task=target; g->rights=rights;
        return Ok;
    }
    uint32_t canMap(uint32_t caller,uint32_t rights) const {
        if (!access(rights)) return BadArgument;
        const auto* g=find(caller);
        if (!owner || !g || (g->rights&rights)!=rights) return Denied;
        return g->mapped ? Busy : Ok;
    }
    unsigned mappings() const {
        unsigned n=0; for (const auto& g:grants) if (g.mapped) ++n; return n;
    }
    // Caller has removed this task's PTEs before clearing its registration.
    void unmapped(Grant& g) {
        g.mapped=0;
        if (!owner) g={};
    }
    void retire() {
        owner=0;
        for (auto& g:grants) if (!g.mapped) g={};
    }
    bool disposable() const { return handle && !owner && !mappings(); }
};
class Table {
    Object objects[SharedSlots]{};
public:
    Object* at(unsigned i) { return i<SharedSlots && objects[i].handle ? &objects[i] : nullptr; }
    Object* find(uint32_t handle) {
        for (auto& o:objects) if (handle && o.handle==handle) return &o;
        return nullptr;
    }
    unsigned slot(const Object& o) const { return unsigned(&o-objects); }
    uint32_t insert(uint32_t handle,uint32_t owner,uint32_t physical,uint32_t bytes,bool privateSurface=false) {
        if (!handle || handle>=0x80000000u || !owner || !physical || (physical&4095) ||
            !bytes || bytes>SharedMaxBytes || find(handle)) return BadArgument;
        for (auto& o:objects) if (!o.handle) {
            o={}; o.handle=handle; o.owner=owner; o.physical=physical; o.bytes=bytes; o.privateSurface=privateSurface;
            o.grants[0]={owner,SharedReadWrite,0};
            return Ok;
        }
        return Busy;
    }
    bool erase(Object& o) { if (!o.disposable()) return false; o={}; return true; }
    unsigned size() const {
        unsigned n=0; for (const auto& o:objects) if (o.handle) ++n; return n;
    }
    unsigned mappings() const {
        unsigned n=0; for (const auto& o:objects) n+=o.mappings(); return n;
    }
    unsigned pages() const {
        unsigned n=0; for (const auto& o:objects) if (o.handle) n+=(o.bytes-1)/4096+1; return n;
    }
};
static_assert(sizeof(Table)<=65536,"bounded shared registry");
}
