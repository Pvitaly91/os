#include "shared_runtime.hpp"
#include "core/shared.hpp"
#include "physical.hpp"
#include "task_runtime.hpp"
#include "machine.h"
#include <stddef.h>

inline void* operator new(size_t,void* p) noexcept { return p; }
namespace os::x86 {
namespace {
using namespace user;
shared::Table* registry;
uint32_t lastHandle;
shared::Object* find(uint32_t handle) { return registry ? registry->find(handle) : nullptr; }
uint32_t addressOf(const shared::Object& o) { return vm::SharedBase+registry->slot(o)*SharedStride; }
bool freeRegistry() {
    if (!registry || registry->size()) return true;
    auto* old=registry;
    if (!release(old,memory::Owner::Kernel)) return false;
    registry=nullptr; return true;
}
bool collect(shared::Object& o) {
    if (!o.disposable()) return true;
    // No remaining user mapping: only now return the physical backing.
    if (!releaseBuffer(reinterpret_cast<void*>(o.physical),memory::Owner::Shared)) return false;
    return registry->erase(o);
}
bool unmap(shared::Object& o,shared::Grant& g,vm::Directory dir) {
    if (g.mapped && !vm::unmapShared(dir,registry->slot(o),o.physical,o.bytes)) return false;
    o.unmapped(g);
    return true;
}
}
uint32_t sharedCreate(uint32_t bytes,bool surface) {
    if (!bytes || bytes>SharedMaxBytes) return BadArgument;
    if (userStopping()) return Interrupted;
    if (lastHandle==0x7fffffffu) return Unavailable; // never recycle a handle during a boot
    if (!registry) {
        auto* p=allocate(sizeof(shared::Table),memory::Owner::Kernel);
        if (!p) return Unavailable;
        registry=new (p) shared::Table{};
    }
    if (registry->size()==SharedSlots) return Busy;
    auto* backing=allocateBuffer(bytes,memory::Owner::Shared);
    if (!backing) { freeRegistry(); return Unavailable; }
    const auto handle=++lastHandle;
    const auto rc=registry->insert(handle,currentTask(),reinterpret_cast<uint32_t>(backing),bytes,surface);
    if (rc!=Ok) {
        releaseBuffer(backing,memory::Owner::Shared); freeRegistry(); return rc;
    }
    return handle;
}
uint32_t sharedGrant(const SharedGrantRequest& r) {
    auto* o=find(r.handle);
    if (!o) return NoPeer;
    if (o->privateSurface) return Denied;
    if (o->owner!=currentTask()) return Denied;
    if (userStopping()) return Interrupted;
    if (r.rights && !userTarget(r.task,Shared)) return NoPeer;
    return o->grant(currentTask(),r.task,r.rights);
}
uint32_t sharedMap(uint32_t handle,uint32_t rights,SharedView& out,bool surface) {
    auto* o=find(handle);
    if (!o) return NoPeer;
    if (o->privateSurface!=surface) return Denied;
    if (userStopping()) return Interrupted;
    const auto rc=o->canMap(currentTask(),rights);
    if (rc!=Ok) return rc;
    if (!vm::mapShared(registry->slot(*o),o->physical,o->bytes,(rights&SharedWrite)!=0)) return Unavailable;
    o->find(currentTask())->mapped=rights;
    out={addressOf(*o),o->bytes,vm::pageCount(o->bytes)*vm::Page,rights};
    return Ok;
}
uint32_t sharedUnmap(uint32_t handle) {
    auto* o=find(handle);
    if (!o) return NoPeer;
    if (o->privateSurface) return Denied;
    auto* g=o->find(currentTask());
    if (!g) return Denied;
    if (!g->mapped) return BadArgument;
    return unmap(*o,*g,vm::current()) && collect(*o) && freeRegistry() ? Ok : Unavailable;
}
uint32_t sharedClose(uint32_t handle,bool surface) {
    auto* o=find(handle);
    if (!o) return NoPeer;
    if (o->privateSurface!=surface) return Denied;
    if (!o->owner || o->owner!=currentTask()) return Denied;
    auto* g=o->find(currentTask());
    if (!g || !unmap(*o,*g,vm::current())) return Unavailable;
    o->retire();
    return collect(*o) && freeRegistry() ? Ok : Unavailable;
}
uint32_t sharedInfo(uint32_t handle,SharedRecord& out,bool surface) {
    auto* o=find(handle);
    if (!o) return NoPeer;
    if (o->privateSurface!=surface) return Denied;
    const auto* g=o->find(currentTask());
    if (!g) return Denied;
    out={o->owner,o->bytes,vm::pageCount(o->bytes)*vm::Page,g->rights,g->mapped,g->mapped?addressOf(*o):0};
    return Ok;
}
const uint32_t* sharedSurfaceBacking(uint32_t handle,uint32_t owner,uint32_t bytes) {
    const auto* o=find(handle);
    if(!o || !o->privateSurface || o->owner!=owner || o->bytes!=bytes)return nullptr;
    const auto* g=o->find(owner);
    if(!g || g->mapped!=SharedReadWrite)return nullptr;
    // The stable supervisor buffer (identity or alias) is mapped in every CR3.
    return reinterpret_cast<const uint32_t*>(o->physical);
}
bool sharedDetach(uint32_t id,vm::Directory dir) {
    if (!registry) return true;
    for (unsigned i=0;i<SharedSlots;++i) if (auto* o=registry->at(i)) {
        if (auto* g=o->find(id)) {
            if (!unmap(*o,*g,dir)) return false;
            *g={};
        }
        if (o->owner==id) o->retire();
        if (!collect(*o)) return false;
    }
    return freeRegistry();
}
uint32_t sharedOwnedKiB(uint32_t task) {
    uint32_t pages=0;
    if(registry)for(unsigned i=0;i<SharedSlots;++i)if(auto* o=registry->at(i))
        if(o->owner==task)pages+=vm::pageCount(o->bytes);
    return pages*4;
}
bool sharedIdle() {
    logNumber("SHM EXIT objects=",registry?registry->size():0);
    logNumber(" mappings=",registry?registry->mappings():0);
    logNumber(" pages=",registry?registry->pages():0);
    serial("\r\n");
    return !registry;
}
}
