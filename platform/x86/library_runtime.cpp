#include "library_runtime.hpp"
#include "application_runtime.hpp"
#include "task_runtime.hpp"
#include "physical.hpp"
#include "modules.hpp"
#include "machine.h"
#include <string.h>

namespace os::x86 {
namespace {
using namespace user;
using memory::Owner;
static_assert(module::UserLibraryCount==vm::LibrarySlots,"library slots");
struct Mapping {uint32_t pid;uint8_t* data;};
struct Image {
    uint8_t* backing;
    uint32_t bytes,ro,entry;
    Mapping maps[app::MaxTasks];
    unsigned users() const {unsigned n=0;for(auto& m:maps)if(m.pid)++n;return n;}
    Mapping* find(uint32_t pid) {for(auto& m:maps)if(m.pid==pid)return &m;return nullptr;}
};
Image images[module::UserLibraryCount];
uint32_t base(unsigned slot) {return vm::LibraryBase+slot*vm::LibraryStride;}
uint32_t physical(void* p) {return reinterpret_cast<uint32_t>(p);}
void describe(module::Id id,unsigned slot,Image& i,LibraryView& out) {
    out={uint32_t(id),module::Abi,base(slot),i.entry,i.bytes,i.ro,i.bytes-i.ro,i.users()};
}
bool collect(Image& i,unsigned slot) {
    if(!i.backing || i.users())return true;
    if(!releaseBuffer(i.backing,Owner::Library))return false;
    i={};logNumber("LIB FREE slot=",slot);serial("\r\n");return true;
}
}
uint32_t libraryOpen(module::Id id,uint32_t abi,user::LibraryView& out) {
    using namespace user;
    const auto slot=module::userLibrarySlot(id);
    if(slot>=module::UserLibraryCount)return Denied;
    if(abi!=module::Abi)return BadArgument;
    if(userStopping())return Interrupted;
    auto& i=images[slot];
    const uint32_t pid=currentTask();
    if(!pid)return Denied;
    if(i.find(pid)){describe(id,slot,i,out);return Ok;}
    auto* m=i.find(0);
    if(!m)return Busy;
    if(!i.backing) {
        uint8_t* image=nullptr;uint32_t bytes=0;
        auto rc=readUserLibrary(id,image,bytes);
        if(rc!=Ok)return rc;
        const auto entry=module::placeLibrary(*module::find(id),image,bytes,base(slot));
        if(!entry){releaseBuffer(image,Owner::Library);return BadArgument;}
        i.backing=image;i.bytes=bytes;i.ro=module::word(image,module::WritableRva);i.entry=entry;
    }
    const auto privateBytes=i.bytes-i.ro;
    auto* data=privateBytes?static_cast<uint8_t*>(allocateBuffer(privateBytes,Owner::Library)):nullptr;
    if(privateBytes && !data){collect(i,slot);return (module::formatLibrary(id)||id==module::Id::UiFx)?OutOfMemory:Unavailable;}
    if(data)memcpy(data,i.backing+i.ro,privateBytes);
    if(!vm::mapLibrary(slot,physical(i.backing),physical(data),i.bytes,i.ro)) {
        if(data)releaseBuffer(data,Owner::Library);
        collect(i,slot);return (module::formatLibrary(id)||id==module::Id::UiFx)?OutOfMemory:Unavailable;
    }
    *m={pid,data};
    describe(id,slot,i,out);
    logNumber("LIB MAP pid=",pid);logNumber(" slot=",slot);
    logNumber(" code=",physical(i.backing));logNumber(" data=",physical(data));
    logNumber(" ro=",i.ro);logNumber(" rw=",privateBytes);logNumber(" users=",out.users);serial("\r\n");
    return Ok;
}
uint32_t libraryInfo(module::Id id,uint32_t abi,user::LibraryView& out) {
    using namespace user;
    const auto slot=module::userLibrarySlot(id);
    if(slot>=module::UserLibraryCount)return Denied;
    if(abi!=module::Abi)return BadArgument;
    auto& i=images[slot];
    if(!i.find(currentTask()))return NoPeer;
    describe(id,slot,i,out);return Ok;
}
bool librariesDetach(uint32_t pid,vm::Directory dir) {
    for(unsigned slot=0;slot<module::UserLibraryCount;++slot) {
        auto& i=images[slot];
        if(auto* m=i.find(pid)) {
            if(!vm::unmapLibrary(dir,slot,physical(i.backing),physical(m->data),i.bytes,i.ro))return false;
            if(m->data && !releaseBuffer(m->data,Owner::Library))return false;
            *m={};
            logNumber("LIB UNMAP pid=",pid);logNumber(" slot=",slot);logNumber(" users=",i.users());serial("\r\n");
            if(!collect(i,slot))return false;
        }
    }
    return true;
}
bool librariesIdle() {
    unsigned loaded=0,mapped=0;
    for(auto& i:images){if(i.backing)++loaded;mapped+=i.users();}
    logNumber("LIB EXIT images=",loaded);logNumber(" mappings=",mapped);serial("\r\n");
    return !loaded && !mapped;
}
}
