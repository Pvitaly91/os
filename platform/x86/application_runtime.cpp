#include "core/hal.hpp"
#include "application_runtime.hpp"
#include "apps/desktop_items.hpp"
#include "core/applications.hpp"
#include "core/tasks.hpp"
#include "task_runtime.hpp"
#include "physical.hpp"
#include "virtual.hpp"
#include "interrupts.hpp"
#include "modules.hpp"
#include "machine.h"
#include <string.h>

inline void* operator new(size_t,void* p) noexcept { return p; }
namespace os::x86 {
namespace {
using namespace user;
using module::Id;
using memory::Owner;
Files* mountedFiles;
struct Resident { uint8_t* data; Code code; uint32_t bytes; };
Resident residents[sizeof(module::all)/sizeof(module::all[0])];
uint32_t lastLoadStatus;
application::Table* registry;
void line(const char* prefix,const char* info) {
    serial(prefix); serial(info); serial("\r\n");
}
Code failure(const module::Spec& spec,const char* reason,uint32_t code,uint32_t& status) {
    line("MODULE ERROR ",spec.path); line("REASON ",reason);
    status=code; return nullptr;
}
// Same validated OSM1 loader for resident and legacy foreground components,
// and independent Ring 3 apps. It never enters a program on the caller stack.
Code loadImage(Files& fs,Id id,uint32_t* pid,uint32_t& status,app::Session* windowSession=nullptr,const Path* portable=nullptr) {
    const auto* spec=portable && id==Id::External?&module::external:module::find(id);
    if (!spec) { status=BadArgument; return nullptr; }
    const bool program=spec->role==module::Role::Program;
    // Never run the user-only library entry points, even during boot.
    if(spec->role==module::Role::Library && !module::residentLibrary(id)) {status=Denied;return nullptr;}
    if (windowSession ? ((!module::documentProgram(id) && !module::settingsClient(id) && id!=Id::Syscall && id!=Id::AppManager) || !pid) : (module::independentProgram(id) || module::lazyService(id))!=bool(pid)) { status=Denied; return nullptr; }
    if (program && !pid) if (Code resumed=resumeEntry(id)) { status=Ok; return resumed; }
    Resident* resident=program?nullptr:&residents[spec-module::all];
    if(resident && resident->code){status=Ok;return resident->code;}
    Path p; Entry file{};
    if(portable)p=*portable;
    else if (Path::parse(spec->path,p)!=Error::ok) { status=BadArgument; return nullptr; }
    Error e=fs.stat(p,file);
    if (e==Error::ok && (file.directory || (!portable && (!file.system || !file.readOnly)) ||
                        file.size<=4096 || file.size>spec->capacity())) e=Error::invalid;
    if (e!=Error::ok) return failure(*spec,message(e),e==Error::notFound?NoPeer:e==Error::invalid?InvalidImage:e==Error::denied?Denied:Unavailable,status);
    const uint32_t bytes=uint32_t(file.size);
    auto* data=program?static_cast<uint8_t*>(allocateBuffer(bytes,Owner::Image)):
        static_cast<uint8_t*>(allocate(bytes,Owner::Kernel));
    if (!data) return failure(*spec,"Out of memory",OutOfMemory,status);
    size_t got=0; e=fs.read(p,data,bytes,got);
    uint32_t entry=0;
    if (e==Error::ok && got==bytes) {
        if (program) entry=module::placeProgram(*spec,data,bytes,vm::ImageBase);
        else entry=module::placeImage(*spec,data,bytes,reinterpret_cast<uint32_t>(data));
    }
    if (!entry) {
        if (program) releaseBuffer(data,Owner::Image); else release(data,Owner::Kernel);
        return failure(*spec,e==Error::ok?"Invalid module":message(e),e==Error::ok?InvalidImage:Unavailable,status);
    }
    const auto code=reinterpret_cast<Code>(entry);
    if (program) {
        const auto launched=createTask(id,data,bytes,code,windowSession);
        if (!launched) {
            releaseBuffer(data,Owner::Image);
            return failure(*spec,"Cannot allocate task or stack",taskSlotAvailable()?OutOfMemory:TaskLimit,status);
        }
        if (pid) *pid=launched;
        serial("MEM IMAGE "); serial(spec->name);
        logNumber(" base=",reinterpret_cast<uint32_t>(data));
        logNumber(" bytes=",bytes); serial("\r\n");
    }
    if(resident){
        *resident={data,code,bytes};
        serial("MEM RESIDENT ");serial(spec->name);
        logNumber(" base=",reinterpret_cast<uint32_t>(data));logNumber(" bytes=",bytes);serial("\r\n");
    }
    line("LOAD ",p.text()); status=Ok; return code;
}
application::Entry* find(uint32_t pid) { return registry?registry->find(pid):nullptr; }
bool collect() {
    if (!registry || registry->size()) return true;
    auto* old=registry;
    if (!release(old,Owner::Kernel)) return false;
    registry=nullptr; return true;
}
}
bool releaseResidentModules() {
    bool ok=true;
    for(auto& r:residents)if(r.data){
        if(!release(r.data,Owner::Kernel))ok=false;
        r={};
    }
    return ok;
}
bool residentContains(module::Id id,uint32_t base,uint32_t bytes){
    for(unsigned i=0;i<sizeof(module::all)/sizeof(module::all[0]);++i)if(module::all[i].id==id){
        const auto& r=residents[i];const auto start=reinterpret_cast<uint32_t>(r.data);
        return r.data&&bytes&&base>=start&&base-start<r.bytes&&bytes<=r.bytes-(base-start);
    }
    return false;
}
Code loadModule(Files& fs,Id id) {
    mountedFiles=&fs;
    // The shell can hand off directly to its independent launcher. The
    // loader still requires an independent-task PID for this image.
    uint32_t pid=0;
    auto entry=loadImage(fs,id,id==Id::AppManager?&pid:nullptr,lastLoadStatus);
    if(entry && id==Id::AppManager){logNumber("WINDOW TASK pid=",pid);logNumber(" launcher=",currentTask());serial("\r\n");}
    return entry;
}
uint32_t moduleLoadStatus(){return lastLoadStatus;}
uint32_t readUserLibrary(Id id,uint8_t*& image,uint32_t& bytes) {
    const auto* spec=module::find(id);
    if(!spec || !module::userLibrary(id) || spec->role!=module::Role::Library)return Denied;
    if(!mountedFiles)return Unavailable;
    Path p;Entry file{};
    if(Path::parse(spec->path,p)!=Error::ok)return BadArgument;
    const auto e=mountedFiles->stat(p,file);
    if(e!=Error::ok)return e==Error::notFound?NoPeer:Unavailable;
    if(file.directory || !file.system || !file.readOnly || file.size<=4096 || file.size>spec->capacity())return BadArgument;
    const auto n=uint32_t(file.size);
    auto* backing=static_cast<uint8_t*>(allocateBuffer(n,Owner::Library));
    if(!backing)return (module::formatLibrary(id) || id==Id::UiFx)?OutOfMemory:Unavailable;
    size_t got=0;
    const bool complete=mountedFiles->read(p,backing,n,got)==Error::ok && got==n;
    if(!complete || !module::valid(*spec,backing,n)) {
        const bool wrongAbi=complete && id==Id::UiFx && module::word(backing,module::Version)!=module::Abi;
        releaseBuffer(backing,Owner::Library);
        return wrongAbi?InvalidImage:!complete && (module::formatLibrary(id)||id==Id::UiFx)?Unavailable:BadArgument;
    }
    image=backing;bytes=n;return Ok;
}
uint32_t launchWindow(const app::Session& session,Id id) {
    if (!mountedFiles) return Unavailable;
    if(userStopping())return Interrupted;
    if(!taskSlotAvailable())return TaskLimit;
    auto* copy=static_cast<app::Session*>(allocate(sizeof(app::Session),Owner::Kernel));
    if(!copy)return OutOfMemory;
    new (copy) app::Session(session);
    // Only the kernel-owned retained desktop popup may carry a launch hint.
    const bool popup=id==Id::Manager && session.notice==app::desktop::ContextNotice;
    copy->notice=popup?app::desktop::ContextNotice:nullptr;copy->editorWindow={};if(!popup)copy->filesWindow={};
    uint32_t pid=0,status=Unavailable;
    if(!loadImage(*mountedFiles,id,&pid,status,copy)){release(copy,Owner::Kernel);return status;}
    logNumber("WINDOW TASK pid=",pid); logNumber(" launcher=",currentTask()); serial("\r\n");
    return pid;
}
static uint32_t launch(Id id,uint32_t flags,const void* arguments,uint32_t bytes,const Path* portable) {
    if (!application::valid(uint32_t(id),flags,bytes) || (bytes && !arguments)) return BadArgument;
    if (module::windowProgram(id) && !windowLauncher()) return Denied;
    const auto launcher=currentTask();
    if (!launcher || !mountedFiles) return Unavailable;
    if (userStopping()) return Interrupted;
    if (!taskSlotAvailable()) return TaskLimit;
    if (!registry) {
        auto* p=allocate(sizeof(application::Table),Owner::Kernel);
        if (!p) return OutOfMemory;
        registry=new (p) application::Table{};
    }
    if (!registry->vacant()) return TaskLimit;
    void* copy=nullptr;
    if (bytes) {
        copy=allocate(bytes,Owner::Kernel);
        if (!copy) { collect(); return OutOfMemory; }
        memcpy(copy,arguments,bytes);
    }
    uint32_t pid=0,status=Unavailable;
    // Ring 0 does not hand off during this code path. The child only becomes
    // runnable after its checked image, argument copy and record are complete.
    if (!loadImage(*mountedFiles,id,&pid,status,nullptr,portable)) {
        if (copy) release(copy,Owner::Kernel);
        collect(); return status;
    }
    if (!registry->insert(pid,launcher,uint32_t(id),flags,bytes,copy)) {
        // Violating the reservation invariant is a kernel bug, not an
        // untracked process that can be allowed to execute.
        __asm cli
        serial("PANIC application registry\r\n");
        for (;;) { __asm hlt }
    }
    logNumber("APP LAUNCH pid=",pid); logNumber(" launcher=",launcher);
    logNumber(" bytes=",bytes); logNumber(" flags=",flags);
    serial(" "); serial(module::filename(id)); serial("\r\n");
    return pid;
}
uint32_t launchApplication(Id id,uint32_t flags,const void* arguments,uint32_t bytes) {
    if(id==Id::External || id==Id::Dialog)return Denied; // only the path API can launch these
    return launch(id,flags,arguments,bytes,nullptr);
}
uint32_t launchDialogProgram() {
    uint32_t pid=0,rc=Unavailable;
    return mountedFiles && loadImage(*mountedFiles,Id::Dialog,&pid,rc)?pid:rc;
}
uint32_t launchSystemService(module::Id id) {
    uint32_t pid=0,rc=Unavailable;
    return module::lazyService(id) && mountedFiles && loadImage(*mountedFiles,id,&pid,rc)?pid:rc;
}
uint32_t launchExternal(const Path& program,const Path& document) {
    if(!program.drive() || program.root() || app::systemPath(program))return Denied;
    return launch(Id::External,AppDetached,document.text(),uint32_t(strlen(document.text())+1),&program);
}
uint32_t applicationInfo(uint32_t pid,AppRecord& out) {
    const auto caller=currentTask();
    auto* e=find(pid?pid:caller);
    if (!e) return NoPeer;
    if (!application::Table::visible(*e,caller)) return Denied;
    out=e->record; return Ok;
}
uint32_t applicationArguments(void* buffer,uint32_t capacity) {
    const auto* e=find(currentTask());
    const auto bytes=e?e->record.argumentBytes:0;
    if (capacity<bytes) return BadArgument;
    if (bytes) memcpy(buffer,e->arguments,bytes);
    return bytes;
}
uint32_t applicationWait(const AppWaitRequest& r,AppRecord& out) {
    const bool forever=r.timeout==AppForever;
    if (!r.pid || (!forever && r.timeout>0x7fffffffu)) return BadArgument;
    const auto owner=currentTask(),deadline=hal::ticks()+r.timeout;
    for (;;) {
        if (userStopping()) return Interrupted;
        if (!registry) return NoPeer;
        const auto rc=registry->consume(r.pid,owner,out);
        if (rc!=Busy) { if (rc==Ok && !collect()) return Unavailable; return rc; }
        if (!forever && (!r.timeout || task::due(hal::ticks(),deadline))) return Timeout;
        if (!waitApplication(r.pid,deadline,forever)) return Interrupted;
    }
}
uint32_t applicationDetach(uint32_t pid) {
    if (!registry) return NoPeer;
    const auto rc=registry->detach(pid,currentTask());
    return rc==Ok && !collect()?Unavailable:rc;
}
bool applicationCompleted(uint32_t launcher,uint32_t pid) {
    const auto* e=find(pid);
    return !e || !application::Table::joinable(*e,launcher) || e->record.state==AppExited;
}
bool applicationExit(uint32_t pid,uint32_t code,uint32_t kind) {
    if (!registry) return true;
    if (auto* e=find(pid)) {
        if (e->arguments && !release(e->arguments,Owner::Kernel)) return false;
        e->arguments=nullptr;
        logNumber("APP EXIT pid=",pid); logNumber(" code=",code);
        logNumber(" kind=",kind); serial("\r\n");
        if (!registry->finish(pid,code,kind)) return false;
    }
    registry->launcherExit(pid);
    return collect();
}
bool applicationsIdle() {
    logNumber("APP MANAGER EXIT records=",registry?registry->size():0);
    logNumber(" arguments=",registry?registry->argumentBlocks():0); serial("\r\n");
    return !registry;
}
}
