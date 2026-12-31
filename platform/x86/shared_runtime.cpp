#include "shared_runtime.hpp"
#include "core/shared.hpp"
#include "physical.hpp"
#include "task_runtime.hpp"
#include "smp_lock.hpp"
#include "smp_runtime.hpp"
#include "machine.h"
#include <stddef.h>

inline void* operator new(size_t,void* p) noexcept { return p; }
namespace os::x86 {
namespace {
using namespace user;
shared::Table* registry;
// APs never wait for the registry lock or modify kernel aliases, since a
// BSP mutation may quiesce AP address spaces while holding this lock.
SpinLock sharedLock;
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
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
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
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
    auto* o=find(r.handle);
    if (!o) return NoPeer;
    if (o->privateSurface) return Denied;
    if (o->owner!=currentTask()) return Denied;
    if (userStopping()) return Interrupted;
    if (r.rights && !userTarget(r.task,Shared)) return NoPeer;
    return o->grant(currentTask(),r.task,r.rights);
}
uint32_t sharedMap(uint32_t handle,uint32_t rights,SharedView& out,bool surface) {
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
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
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
    auto* o=find(handle);
    if (!o) return NoPeer;
    if (o->privateSurface) return Denied;
    auto* g=o->find(currentTask());
    if (!g) return Denied;
    if (!g->mapped) return BadArgument;
    return unmap(*o,*g,vm::current()) && collect(*o) && freeRegistry() ? Ok : Unavailable;
}
uint32_t sharedClose(uint32_t handle,bool surface) {
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
    auto* o=find(handle);
    if (!o) return NoPeer;
    if (o->privateSurface!=surface) return Denied;
    if (!o->owner || o->owner!=currentTask()) return Denied;
    auto* g=o->find(currentTask());
    if (!g || !unmap(*o,*g,vm::current())) return Unavailable;
    o->retire();
    return collect(*o) && freeRegistry() ? Ok : Unavailable;
}
static uint32_t infoLocked(uint32_t owner,uint32_t handle,SharedRecord& out,bool surface) {
    auto* o=find(handle);
    if (!o) return NoPeer;
    if (o->privateSurface!=surface) return Denied;
    const auto* g=o->find(owner);
    if (!g) return Denied;
    out={o->owner,o->bytes,vm::pageCount(o->bytes)*vm::Page,g->rights,g->mapped,g->mapped?addressOf(*o):0};
    return Ok;
}
uint32_t sharedInfo(uint32_t handle,SharedRecord& out,bool surface){
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
    return infoLocked(currentTask(),handle,out,surface);
}
namespace {
// IRQ-off latency budget, not an ABI limit. Large and fragmented buffers
// use the unchanged BSP path. Fallback occurs before publication.
constexpr uint32_t RemoteSharedPages=256;
bool localBacking(const shared::Object& o) {
    return vm::pageCount(o.bytes)<=RemoteSharedPages&&!vm::kernelAliasAddress(o.physical);
}
}
bool sharedTryCreate(uint32_t owner,uint32_t bytes,uint32_t& result){
    if(!bytes||bytes>SharedMaxBytes){result=BadArgument;return true;}
    if(!owner||vm::pageCount(bytes)>RemoteSharedPages)return false;
    // Allocate/zero outside the metadata lock; concurrent CPUs can overlap.
    auto* backing=allocate(bytes,memory::Owner::Shared);
    if(!backing)return false;
    TrySpinGuard guard(sharedLock);
    if(!guard){release(backing,memory::Owner::Shared);return false;}
    result=Unavailable;
    if(lastHandle!=0x7fffffffu){
        if(!registry){
            auto* p=allocate(sizeof(shared::Table),memory::Owner::Kernel);
            if(p)registry=new (p) shared::Table{};
        }
        if(registry){
            if(registry->size()==SharedSlots)result=Busy;
            else{
                const auto handle=++lastHandle;
                result=registry->insert(handle,owner,reinterpret_cast<uint32_t>(backing),bytes);
                if(result==Ok){result=handle;return true;}
            }
        }
    }
    release(backing,memory::Owner::Shared);freeRegistry();return true;
}
bool sharedTryMap(uint32_t owner,vm::Directory dir,uint32_t handle,uint32_t rights,SharedView& out,uint32_t& result){
    TrySpinGuard guard(sharedLock);if(!guard)return false;
    auto* o=find(handle);
    if(!o){result=NoPeer;return true;}
    if(o->privateSurface){result=Denied;return true;}
    result=o->canMap(owner,rights);if(result!=Ok)return true;
    if(!localBacking(*o))return false;
    bool ok=false;
    if(!vm::tryMapSharedRemote(dir,registry->slot(*o),o->physical,o->bytes,(rights&SharedWrite)!=0,ok))return false;
    if(!ok){result=Unavailable;return true;}
    o->find(owner)->mapped=rights;
    out={addressOf(*o),o->bytes,vm::pageCount(o->bytes)*vm::Page,rights};return true;
}
bool sharedTryUnmap(uint32_t owner,vm::Directory dir,uint32_t handle,uint32_t& result){
    TrySpinGuard guard(sharedLock);if(!guard)return false;
    auto* o=find(handle);
    if(!o){result=NoPeer;return true;}
    if(o->privateSurface){result=Denied;return true;}
    auto* g=o->find(owner);
    if(!g){result=Denied;return true;}
    if(!g->mapped){result=BadArgument;return true;}
    if(!localBacking(*o))return false;
    bool ok=false;
    if(!vm::tryUnmapSharedRemote(dir,registry->slot(*o),o->physical,o->bytes,ok))return false;
    if(!ok){result=Unavailable;return true;}
    o->unmapped(*g);
    result=collect(*o)&&freeRegistry()?Ok:Unavailable;return true;
}
bool sharedTryClose(uint32_t owner,vm::Directory dir,uint32_t handle,uint32_t& result){
    TrySpinGuard guard(sharedLock);if(!guard)return false;
    auto* o=find(handle);
    if(!o){result=NoPeer;return true;}
    if(o->privateSurface||!o->owner||o->owner!=owner){result=Denied;return true;}
    if(!localBacking(*o))return false;
    auto* g=o->find(owner);
    if(!g){result=Unavailable;return true;}
    if(g->mapped){
        bool ok=false;
        if(!vm::tryUnmapSharedRemote(dir,registry->slot(*o),o->physical,o->bytes,ok))return false;
        if(!ok){result=Unavailable;return true;}
        o->unmapped(*g);
    }
    o->retire();result=collect(*o)&&freeRegistry()?Ok:Unavailable;return true;
}
bool sharedTryRevoke(uint32_t owner,const SharedGrantRequest& r,uint32_t& result){
    if(r.rights)return false; // BSP validates target task and capabilities
    TrySpinGuard guard(sharedLock);if(!guard)return false;
    auto* o=find(r.handle);
    result=o?o->grant(owner,r.task,0):NoPeer;return true;
}
bool sharedTryInfo(uint32_t owner,uint32_t handle,SharedRecord& out,uint32_t& result){
    TrySpinGuard guard(sharedLock);if(!guard)return false;
    result=infoLocked(owner,handle,out,false);return true;
}
const uint32_t* sharedSurfaceBacking(uint32_t handle,uint32_t owner,uint32_t bytes) {
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
    const auto* o=find(handle);
    if(!o || !o->privateSurface || o->owner!=owner || o->bytes!=bytes)return nullptr;
    const auto* g=o->find(owner);
    if(!g || g->mapped!=SharedReadWrite)return nullptr;
    // The stable supervisor buffer (identity or alias) is mapped in every CR3.
    return reinterpret_cast<const uint32_t*>(o->physical);
}
bool sharedDetach(uint32_t id,vm::Directory dir) {
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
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
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
    uint32_t pages=0;
    if(registry)for(unsigned i=0;i<SharedSlots;++i)if(auto* o=registry->at(i))
        if(o->owner==task)pages+=vm::pageCount(o->bytes);
    return pages*4;
}
bool sharedIdle() {
    IrqSpinGuard guard(sharedLock,smpCanSchedule());
    logNumber("SHM EXIT objects=",registry?registry->size():0);
    logNumber(" mappings=",registry?registry->mappings():0);
    logNumber(" pages=",registry?registry->pages():0);
    serial("\r\n");
    return !registry;
}
}
