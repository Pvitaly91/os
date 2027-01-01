#include "core/user_policy.hpp"
#include "task_runtime.hpp"
#include "smp_runtime.hpp"
#include "apps/file_open.hpp"
#include "core/drag_drop.hpp"
#include "core/tasks.hpp"
#include "core/storage_gate.hpp"
#include "storage/block.h"
#include "clock_runtime.hpp"
#include "core/windows.hpp"
#include "physical.hpp"
#include "machine.h"
#include "interrupts.hpp"
#include "virtual.hpp"
#include "modules.hpp"
#include "core/app_metadata.hpp"
#include "core/app_registry.hpp"
#include "core/user_calls.hpp"
#include "core/api_error.hpp"
#include "ipc_runtime.hpp"
#include "window_runtime.hpp"
#include "document_runtime.hpp"
#include "shared_runtime.hpp"
#include "surface_runtime.hpp"
#include "core/surface.hpp"
#include "sync_runtime.hpp"
#include "application_runtime.hpp"
#include "library_runtime.hpp"
#include "device_runtime.hpp"
#include "core/panel_protocol.hpp"
#include "core/display_protocol.hpp"
#include "core/wm_protocol.hpp"
#include "core/ipc.hpp"
#include "core/hal.hpp"
#include <string.h>

inline void* operator new(size_t,void* p) noexcept { return p; }

namespace os::x86 {
namespace {
using namespace app;
using memory::Owner;
constexpr unsigned StackBytes=96*1024, UserKernelBytes=16*1024, WindowKernelBytes=32*1024, ForeKernelBytes=48*1024;
constexpr uint32_t Canary=0x7354414b;
constexpr unsigned GuardWords=16, FpBytes=512, LogBytes=4096;
constexpr unsigned StackReserve=GuardWords*4+FpBytes+LogBytes;
static_assert(UserKernelBytes>StackReserve+8192,"supervisor stack reserve");
constexpr uint32_t Quantum=2; // PIT ticks, nominally 20 ms at 100 Hz
struct Projected {
    GuiWindow win;
    GuiPlacement placement;
    uint16_t cells[80*25];
    bool dirty;
};
struct NativeEvent {int key;Pointer pointer;};
using NativeQueue=ipc::Queue<NativeEvent,24>;
struct Context {
    uint8_t* image;
    Code entry;
    uint32_t* stack;
    void* sp;
    uint32_t imageBytes, logUsed, stackBytes, kernelBytes,waitPid;
    hal::AddressSpace directory;
    Session* windowSession;
    uint32_t hostOwner,hostChild,hostIndex,hostReply;
    uint32_t launchChild,launchStatus;
    Projected* projected;
    bool user, faulted, entered, ipcForever;
    uint32_t cpuTicks,refreshDeadline,watchSince,watchMask,presentation,pnpSeen;
    bool monitoring,ending,wakeAfterLaunch,fastFrame;
    bool storageCall;
    uint32_t storageWaitMask;
    StorageWork* storageWork;
    NativeQueue* input;
    uint32_t cpuFraction;
    union {
        int (*ready)();
        uint32_t deadline;
        Action result;
        uint32_t syncResult;
        uint32_t exitCode;
    };
    void* fp() const { return stack+GuardWords; }
    char* log() const { return reinterpret_cast<char*>(stack)+GuardWords*4+FpBytes; }
};
/* Stable context blocks allocated on first use and returned once empty. */
struct ContextStore {
    static constexpr unsigned Block=8;
    Context* blocks[(task::Capacity+Block-1)/Block]{};
    Context& operator[](unsigned slot){return blocks[slot/Block][slot%Block];}
    const Context& operator[](unsigned slot) const{return blocks[slot/Block][slot%Block];}
    bool ensure(unsigned slot){
        if(slot>=task::Capacity)return false;
        auto*& p=blocks[slot/Block];
        if(!p){p=static_cast<Context*>(allocate(sizeof(Context)*Block,Owner::Kernel));if(!p)return false;memset(p,0,sizeof(Context)*Block);}
        return true;
    }
    bool releaseEmpty(unsigned slot,const task::Table& table){
        auto*& p=blocks[slot/Block];if(!p)return true;
        unsigned first=slot/Block*Block;
        for(unsigned i=first;i<first+Block && i<task::Capacity;++i)if(table.at(i))return true;
        if(!release(p,Owner::Kernel))return false;p=nullptr;return true;
    }
};
struct RuntimeState {
    task::Table table{};
    ContextStore contexts{};
    void* kernelSp=nullptr;
    const Services* services=nullptr;
    Session* session=nullptr;
    bool stopping=false;
    uint32_t opening=0;
    unsigned critical=0;
    uint32_t dispatches=0,idles=0,preemptions=0,deferred=0,sliceEnd=0,busyTicks=0;
    bool idle=false;
    storage::Gate storageGate{};
    uint32_t storagePeak=0,storageRemote=0,storageFallback=0,cacheRemote=0,cacheActive=0,cacheTrimAt=0;
    StorageWork metadataWork{};
    uint32_t* metadataStack=nullptr;
    uint32_t metadataMask=0,metadataAt=0,metadataRuns=0,metadataErrors=0;
    unsigned metadataSlot=0;
    int metadataResult=0;
    uint32_t storageWaits=0,diskYields=0,diskSleeps=0,nativeDeferred=0;
    uint32_t accountClock=0,wallTicks=0,wallFraction=0,busyFraction=0;
    uint32_t rpcCount[3]{},rpcMax[3]{};
    __declspec(align(16)) uint8_t kernelFp[FpBytes]{};
    __declspec(align(16)) uint8_t initialFp[FpBytes]{};
    unsigned fpMode=0;
    unsigned panelSlot=task::None,panelCaller=task::None;
    bool panelStopping=false,panelDone=false,panelDelivered=false;
    uint32_t panelToken=0,panelDeadline=0,panelDraws=0,panelHits=0;
    const user::PanelRequest* panelRequest=nullptr;
    user::SurfaceSubmitRequest panelCommit{};
    uint32_t panelShellSurfaces=0,panelManagedSurfaces=0,panelProjectedSurfaces=0;
    SurfaceLease panelSurface{},shellSurface{};
    user::PanelResponse* panelResponse=nullptr; // supervisor-stack buffer, never user VA
    unsigned displaySlot=task::None,displayCaller=task::None;
    bool displayStopping=false,displayDone=false,displayDelivered=false;
    uint32_t displayToken=0,displayDeadline=0,displayJobs=0,displayBlits=0,displayRejected=0;
    const user::DisplayRequest* displayRequest=nullptr; // synchronous supervisor snapshot
    user::DisplayResponse* displayResponse=nullptr;
    unsigned wmSlot=task::None,wmCaller=task::None;
    bool wmStopping=false,wmDone=false,wmDelivered=false;
    uint32_t wmToken=0,wmDeadline=0,wmPlaces=0,wmRoutes=0,wmGeometry=0,wmRejected=0;
    const user::WmRequest* wmRequest=nullptr;
    user::WmResponse* wmResponse=nullptr;
};
static_assert(sizeof(RuntimeState)<=8192,"bounded scheduler state");
RuntimeState* state;
struct ModalLink {
    uint32_t owner,child,windowOwner,error;
    bool replied,done;
    user::ModalRequest request;
    user::ModalResponse response;
};
ModalLink* dialogs[window::Capacity]{};
ModalLink* modalFor(uint32_t id,bool child){
    for(auto* d:dialogs)if(d && (child?d->child:d->owner)==id)return d;
    return nullptr;
}
bool modalWaiting(uint32_t id){auto* d=modalFor(id,false);return d && !d->done;}
__declspec(noreturn) void panic() {
    __asm cli
    serial("PANIC task context or stack\r\n");
    for (;;) { __asm hlt }
}
void check(const Context& c) {
    for (unsigned i=0;i<GuardWords;++i) if (c.stack[i]!=Canary) {serial("TASK STACK CANARY\r\n");panic();}
    const uint32_t base=c.user ? reinterpret_cast<uint32_t>(c.stack) : vm::StackBase;
    const uint32_t top=base+(c.user ? c.kernelBytes : c.stackBytes);
    if (reinterpret_cast<uint32_t>(c.sp)<base+StackReserve ||
        reinterpret_cast<uint32_t>(c.sp)>top-40) {logNumber("TASK STACK SP=",reinterpret_cast<uint32_t>(c.sp));logNumber(" base=",base);logNumber(" top=",top);serial("\r\n");panic();}
}
void report(const char* event,unsigned slot) {
    const auto& t=*state->table.at(slot);
    logNumber(event,t.id);
    serial(" "); serial(module::filename(t.program)); serial("\r\n");
}
void flush(Context& c) {
    if (c.logUsed) {
        c.log()[c.logUsed]=0;
        serial(c.log());
        c.logUsed=0;
    }
}
// Complete per-task COM1 lines cannot be interleaved by a timer handoff.
// The buffer is in the reserved bottom of this task's existing stack.
void taskLog(const char* text) {
    const auto slot=state->table.current();
    if (slot==task::None) { serial(text); return; }
    auto& c=state->contexts[slot];
    while (*text) {
        const char ch=*text++;
        c.log()[c.logUsed++]=ch;
        if (ch=='\n' || c.logUsed==LogBytes-1) flush(c);
    }
}
void critical(bool enter) {
    if (enter) ++state->critical;
    else if (state->critical) --state->critical;
    else panic();
}
void switchOut(unsigned slot) {
    auto& c=state->contexts[slot];
    hal::active()->execution.switchContext(&c.sp,state->kernelSp,c.fp(),state->kernelFp,hal::active()->addressSpaces.kernel());
    if (state->table.current()!=slot) panic();
}
// HAL elapsed-time accounting, including sub-scheduler-tick intervals. The IRQ path
// samples at least every 10 ms; the unsigned delta tolerates counter wrap.
void charge(uint32_t elapsed,uint32_t& ticks,uint32_t& fraction){
    constexpr uint32_t unit=1000000; // 10 ms in HAL 10 ns units
    ticks+=elapsed/unit;fraction+=elapsed%unit;
    if(fraction>=unit){fraction-=unit;++ticks;}
}
void account(){
    const auto flags=hal::irqSave();
    const uint32_t now=hal_clock_now(),delta=now-state->accountClock;state->accountClock=now;
    charge(delta,state->wallTicks,state->wallFraction);
    if(!state->idle)charge(delta,state->busyTicks,state->busyFraction);
    const auto slot=state->table.current();
    if(slot!=task::None){auto& c=state->contexts[slot];charge(delta,c.cpuTicks,c.cpuFraction);}
    hal::irqRestore(flags);
}
void recordRpc(unsigned kind,uint32_t start){
    const uint32_t elapsed=(hal_clock_now()-start)/100; // microseconds
    ++state->rpcCount[kind];if(elapsed>state->rpcMax[kind])state->rpcMax[kind]=elapsed;
}
void suspend(TaskState target) {
    const auto slot=state->table.current();
    account();
    if (state->critical || !state->table.suspend(target)) panic();
    switchOut(slot);
}
// A task may sleep inside a serialized filesystem operation, but only at
// explicit ATA checkpoints. Other ordinary file syscalls wait for the lock;
// internal callers (e.g. a compositor's lazy loader) get Busy rather than
// suspending a partially constructed GUI/loader transaction.
bool storageBusy(){return state&&(state->storageGate.busy()||state->cacheActive);}
uint32_t storageDomains(uint32_t mask){
#ifdef OS_IDE_TRACE
    return mask==AllStorage?AllStorage:1;
#else
    return block_domains(mask);
#endif
}
bool storageEnter(uint32_t drives=AllStorage){
    if(!state)return true;
    const auto mask=storageDomains(drives);
    // AP worker borrows the BSP caller's reservation, never touches scheduler state.
    if(const auto remote=smpStorageDomains())return !(mask&~remote);
    const auto slot=state->table.current();
    if(!state->storageGate.canNest(mask,slot))return false;
    while(!state->storageGate.acquire(mask,slot)){
        if(slot==task::None || !state->contexts[slot].storageCall || state->critical || state->opening ||
           state->panelResponse || state->displayResponse || state->wmResponse)return false;
        state->contexts[slot].storageWaitMask=mask;
        ++state->storageWaits;suspend(TaskState::WaitingStorage);
        state->contexts[slot].storageWaitMask=0;
    }
    const auto owners=state->storageGate.owners();
    if(owners>state->storagePeak)state->storagePeak=owners;
    return true;
}
void storageLeave(uint32_t drives=AllStorage){
    if(!state)return;
    const auto mask=storageDomains(drives);
    if(const auto remote=smpStorageDomains()){if(mask&~remote)panic();return;}
    if(!state->storageGate.release(mask,state->table.current()))panic();
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))
        if(t->state==TaskState::WaitingStorage&&state->storageGate.available(state->contexts[i].storageWaitMask,i))state->table.wake(i);
}
void pumpStorageInput(){
    if(!storageBusy() || !state->services->gui || !state->session->mode.width)return;
    const auto& a=*state->services;
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i)){
        auto& c=state->contexts[i];
        if(!c.storageCall || c.hostOwner || !a.gui->owns(t->id) || !a.gui->focused(t->id) || module::windowProgram(t->program))continue;
        if(!c.input){auto* p=allocate(sizeof(NativeQueue),Owner::Kernel);if(!p)return;c.input=new(p) NativeQueue{};}
        // Backpressure: never discard a queued application key or button
        // edge merely to consume more hardware input.
        for(unsigned n=0;n<16 && c.input->count<24 && a.gui->focused(t->id);++n){
            Pointer p{};windowCursor(false);const int key=pollWindowInput(t->id,p);windowCursor(true);
            if(!key)break;if(key<0)continue;
            if(auto* last=c.input->last())if(key==K_POINTER && last->key==K_POINTER &&
                !p.pressed && !last->pointer.pressed && p.buttons==last->pointer.buttons){
                last->pointer=p;continue;
            }
            c.input->push(NativeEvent{key,p});++state->nativeDeferred;
        }
        return;
    }
}
int pendingInput(Pointer* p){
    const auto slot=state->table.current();if(slot==task::None)return 0;
    auto& c=state->contexts[slot];if(!c.input)return 0;
    NativeEvent e{};if(c.input->pop(e)!=user::Ok)return 0;
    if(p)*p=e.pointer;return e.key;
}
bool pause(uint32_t ticks) {
    const auto slot=state->table.current();
    const auto* t=state->table.at(slot);
    if (!t || (!t->background && !state->contexts[slot].user) || state->stopping) return false;
    if (ticks>0x7fffffffu) ticks=0x7fffffffu;
    state->contexts[slot].deadline=hal::ticks()+ticks;
    suspend(ticks ? TaskState::Sleeping : TaskState::Ready);
    return !state->stopping;
}
__declspec(noreturn) void begin() {
    const unsigned slot=state->table.current();
    report("TASK START id=",slot);
    auto& c=state->contexts[slot];
    if (c.user) {
        const auto& t=*state->table.at(slot);
        const auto& s=c.windowSession?*c.windowSession:*state->session;
        const auto& a=*state->services;
        if((wantsProjectedWindow(s.mode,t.program) || (c.windowSession && t.program==module::Id::Syscall)) && a.gui) {
            auto* p=static_cast<Projected*>(allocate(sizeof(Projected),Owner::Kernel));
            if(p) {
                new(p) Projected{};
                for(auto& cell:p->cells)cell=0x1720;
                p->dirty=true;
                windowCursor(false);
                if(a.gui->open(&p->win,&p->placement,s.mode,s.prefs.accent,t.program==module::Id::Syscall?"System call test":"Settings",480,300)){
                    c.projected=p;windowOpened();serial("PROJECTED WINDOW OPEN\r\n");
                }else release(p,Owner::Kernel);
            }
            if(!c.projected){c.result=Action::Rejected;suspend(TaskState::Exited);panic();}
        }
        auto* args=c.stack+c.stackBytes/4-2;
        args[0]=0; args[1]=state->fpMode;
        hal::active()->execution.enterUser(reinterpret_cast<uint32_t>(c.entry),vm::StackBase+c.stackBytes-8);panic();
    }
    c.result=reinterpret_cast<ProgramMain>(c.entry)(state->services,c.windowSession?*c.windowSession:*state->session);
    suspend(TaskState::Exited);
    panic();
}
Action launchAndWait(Action child) {
    const auto slot=state->table.current();
    const auto* t=state->table.at(slot);
    if (slot!=state->table.foreground() || !t) return Action::Rejected;
    const bool settings=child==Action::Launch && module::settingsProvider(state->session->launchModule);
    if(!settings && (t->program!=module::Id::Manager || (child!=Action::Edit && child!=Action::Settings &&
        !(child==Action::Launch && state->session->launchModule==module::Id::Syscall))))return Action::Rejected;
    const auto caller=state->session->caller;
    const auto originalProgram=t->program;
    auto& c=state->contexts[slot];
    c.result=child;
    suspend(TaskState::WaitingChild);
    if(settings){state->session->caller=caller;state->session->launchModule=originalProgram;}
    report(c.result==Action::Shutdown ? "TASK UNWIND id=" : "TASK RESUME id=",slot);
    return c.result;
}
unsigned list(TaskInfo* out,unsigned capacity) { return state->table.list(out,capacity); }
bool endable(unsigned slot) {
    const auto* t=state->table.at(slot);
    if(!t || slot==state->table.current() || t->privilege!=3 || state->contexts[slot].hostChild || modalFor(t->id,false) ||
        (module::location(t->program)==module::Folder::SYSTEM &&
         !(state->stopping && module::lazyService(t->program))) || t->state==TaskState::Exited)return false;
    if(t->background || t->windowed)return true;
    // The primary GUI client is a foreground root in the legacy dispatcher,
    // but its managed window is independent of the other GUI clients.
    // Never cancel a synchronous text parent, or a root with a waiting child.
    const auto* gui=state->services->gui;
    return slot==state->table.foreground() && !t->parent && t->state!=TaskState::WaitingChild &&
        state->session->mode.width && gui && gui->owns(t->id);
}
unsigned taskSnapshot(TaskInfo* out,unsigned capacity,TaskTotals& totals) {
    MemoryStats ram{};appMemory.stats(&ram);
    unsigned n=0;
    // In the broker's kernel context the PIT cannot displace this task.
    // Snapshot all tick counters at a single interrupt boundary.
    __asm cli
    account();totals={state->wallTicks,state->busyTicks,ram.totalKiB,ram.freeKiB};
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i)) {
        if(n<capacity) {
            auto& row=out[n];row=*t;auto& c=state->contexts[i];
            row.cpuTicks=c.cpuTicks;row.flags=(module::location(t->program)==module::Folder::SYSTEM?TaskSystem:0) |
                (endable(i)?TaskEndable:0) | (c.ending?TaskEnding:0);
        }
        ++n;
    }
    __asm sti
    unsigned j=0;
    for(unsigned i=0;i<task::Capacity && j<capacity;++i)if(state->table.at(i)) {
        auto& c=state->contexts[i];
        out[j].ramKiB=hal::active()->addressSpaces.residentKiB(c.directory)+(c.kernelBytes+4095)/4096*4+sharedOwnedKiB(state->table.at(i)->id);
        ++j;
    }
    return n;
}
bool queryTaskMetadata(uint32_t pid,user::ApplicationMetadataResult& result){
    for(unsigned i=0;i<state->table.extent();++i)if(const auto* t=state->table.at(i))if(t->id==pid){
        result={};result.art=-1;
        const auto& c=state->contexts[i];module::PortableMetadata meta{};
        if(t->program==module::Id::External && module::portableMetadata(c.image,c.imageBytes,meta)){
            memcpy(result.name,meta.name,sizeof result.name);result.art=meta.art;return true;
        }
        const auto builtIn=module::metadata(t->program);
        char name[13]{};module::diskFilename(t->program,name);
        const char* title=builtIn.name?builtIn.name:name;
        memcpy(result.name,title,strlen(title)+1);result.art=builtIn.art;return true;
    }
    return false;
}
uint32_t terminateTask(uint32_t pid) {
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))if(t->id==pid) {
        if(!endable(i))return user::Denied;
        state->contexts[i].ending=true;report("TASK TERMINATE REQUEST id=",i);return user::Ok;
    }
    return user::NoPeer;
}
// Files opts in only for a pending preview or a short selection transition. Keep the Task Manager's
// configured interval independent from the interactive document timer.
unsigned refreshInterval(unsigned slot){
    return state->table.at(slot)->program==module::Id::Manager?(state->contexts[slot].fastFrame?2u:5u):taskRefreshTicks();
}
bool monitorTask(bool enable) {
    auto& c=state->contexts[state->table.current()];
    c.monitoring=enable;c.refreshDeadline=hal::ticks()+refreshInterval(state->table.current());return true;
}
bool refreshTaskMonitor(bool consume) {
    const auto slot=state->table.current();
    if(slot==task::None)return false;
    auto& c=state->contexts[slot];
    if(c.pnpSeen){
        const auto revision=pnpStatus().revision;
        if(revision!=c.pnpSeen){if(consume)c.pnpSeen=revision;return true;}
    }
    if(!c.monitoring || !task::due(hal::ticks(),c.refreshDeadline))return false;
    if(consume)c.refreshDeadline=hal::ticks()+refreshInterval(slot);
    return true;
}
bool canLaunchWindow() {
    const auto* t=state->table.at(state->table.current());
    const auto* gui=state->services->gui;
    return t && (t->program==module::Id::Manager || t->program==module::Id::AppManager) && gui && gui->owns(t->id) && gui->focused(t->id) && !state->opening;
}
uint32_t awaitWindow(uint32_t,bool);
bool startBackground(module::Id program) {
    if(program==module::Id::Dialog)return false;
    const auto slot=state->table.current();
    if (slot==task::None || (slot!=state->table.foreground() && !state->contexts[slot].windowSession) || !module::independentProgram(program)) return false;
    const auto pid=launchApplication(program,user::AppDetached,nullptr,0);
    if (!pid || pid>=0x80000000u) return false;
    if (module::windowProgram(program)) {
        return awaitWindow(pid,false)==user::Ok;
    }
    return true;
}
unsigned windowTasks() {
    unsigned n=0;for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))if(t->windowed)++n;
    return n;
}
uint32_t awaitWindow(uint32_t pid,bool transient){
    state->opening=pid;
    const auto slot=state->table.current();
    if(slot==task::None)return user::Ok;
    auto& caller=state->contexts[slot];
    caller.launchChild=pid;caller.launchStatus=user::Unavailable;
    caller.wakeAfterLaunch=transient;
    suspend(TaskState::WaitingWindow);
    caller.wakeAfterLaunch=false;caller.launchChild=0;
    return caller.launchStatus;
}
uint32_t startManagedImpl(module::Id id,const Session& s,bool transient) {
    using namespace user;
    const auto* gui=state->services->gui;
    if(!gui)return Unavailable;
    if(state->opening)return Busy;
    // Do not allow two writable editors to overwrite one document from stale copies.
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i)) {
        const auto* c=state->contexts[i].windowSession?state->contexts[i].windowSession:state->session;
        if(module::settingsClient(id) && t->program==id && !state->contexts[i].hostOwner)return Busy;
        if(id==module::Id::Editor && t->program==id && s.browser.selected.drive() &&
           !c->viewOnly && !s.viewOnly && sameOpenFile(c->browser.selected,s.browser.selected))return Busy;
    }
    if(gui->count()>=window::Capacity)return WindowLimit;
    if(!gui->reserve())return OutOfMemory;
    const auto pid=launchWindow(s,id);
    if(!pid || failed(pid)){gui->cancelReserve();return pid?pid:Unavailable;}
    return awaitWindow(pid,transient);
}
uint32_t startManaged(module::Id id,const Session& s){
    if(id==module::Id::AppManager){
        using namespace user;
        if(state->opening)return Busy;
        const auto pid=launchWindow(s,id);
        if(!pid||failed(pid))return pid?pid:Unavailable;
        return awaitWindow(pid,true);
    }
    return startManagedImpl(id,s,false);
}
bool startWindow() {return startDocumentWindow(module::Id::Editor)==user::Ok;}
void waitWindow() {
    const auto slot=state->table.current();const auto* t=state->table.at(slot);
    const auto owner=windowOwner();
    if(t && state->services->gui && state->services->gui->owns(owner) && !state->services->gui->focused(owner))
        suspend(TaskState::WaitingWindow);
}
void panelComplete() {
    if(!state->panelResponse || state->panelDone)return;
    state->panelDone=true;
    if(state->panelCaller!=task::None && !state->table.wake(state->panelCaller))panic();
}
void displayComplete() {
    if(!state->displayResponse || state->displayDone)return;
    state->displayDone=true;
    if(state->displayCaller!=task::None && !state->table.wake(state->displayCaller))panic();
}
void wmComplete() {
    if(!state->wmResponse || state->wmDone)return;
    state->wmDone=true;
    if(state->wmCaller!=task::None && !state->table.wake(state->wmCaller))panic();
}
void reap(unsigned slot) {
    const auto& t=*state->table.at(slot);
    auto& c=state->contexts[slot];
    const auto pid=t.id;
    smpAbandon(pid);
    const auto kind=c.ending?user::AppTerminated:c.faulted?user::AppFault:user::AppNormal;
    const uint32_t status=c.ending?user::Interrupted:t.background?c.exitCode:0;
    flush(c);
    logNumber("PREEMPT TASK id=",t.id);
    logNumber(" count=",t.preemptions); serial("\r\n");
    report("TASK EXIT id=",slot);
    if(t.program==module::Id::Desktop)detachSystemSurface(state->shellSurface,pid,"shell");
    if(slot==state->panelSlot) {
        detachSystemSurface(state->panelSurface,pid,"panel");
        logNumber("PANEL SURFACE MODES pid=",pid);logNumber(" shell=",state->panelShellSurfaces);
        logNumber(" managed=",state->panelManagedSurfaces);logNumber(" projected=",state->panelProjectedSurfaces);serial("\r\n");
        logNumber("PANEL EXIT pid=",pid);logNumber(" draw=",state->panelDraws);logNumber(" hit=",state->panelHits);serial("\r\n");
        state->panelSlot=task::None;
        panelComplete(); // Fault or premature exit releases the synchronous caller.
    }
    if(slot==state->displaySlot) {
        logNumber("DISPLAY EXIT pid=",pid);logNumber(" jobs=",state->displayJobs);
        logNumber(" blits=",state->displayBlits);logNumber(" rejected=",state->displayRejected);
        logNumber(" code=",status);serial("\r\n");
        state->displaySlot=task::None;
        displayComplete(); // Release a caller even on server fault or timeout.
    }
    if(slot==state->wmSlot) {
        logNumber("WINMGR EXIT pid=",pid);logNumber(" place=",state->wmPlaces);logNumber(" route=",state->wmRoutes);
        logNumber(" geometry=",state->wmGeometry);logNumber(" rejected=",state->wmRejected);logNumber(" code=",status);serial("\r\n");
        state->wmSlot=task::None;wmComplete();
    }
    const bool failedOpen=state->opening==pid;
    if (failedOpen) {
        state->opening=0;
        for(unsigned i=0;i<state->table.extent();++i)if(auto* parent=state->table.at(i)){
            auto& caller=state->contexts[i];
            if(caller.launchChild!=pid)continue;
            caller.launchStatus=c.ending?user::Interrupted:c.launchStatus?c.launchStatus:user::Unavailable;
            if(parent->state==TaskState::WaitingWindow)state->table.wake(i);
        }
    }
    if(auto* d=modalFor(pid,true)){
        d->done=true;
        if(!d->replied || c.faulted || c.ending)d->response={-1,0,{}};
        if(d->response.status<0)d->error=c.ending?user::Interrupted:c.launchStatus?c.launchStatus:user::Unavailable;
        for(unsigned i=0;i<state->table.extent();++i)if(auto* parent=state->table.at(i))if(parent->id==d->owner && parent->state==TaskState::WaitingWindow){state->table.wake(i);break;}
    }
    // A dying owner cannot consume its synchronous reply. Reclaim the
    // broker record and stop only its own modal child.
    for(auto& d:dialogs)if(d && d->owner==pid){
        for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))
            if(t->id==d->child)state->contexts[i].ending=true;
        release(d,Owner::Kernel);d=nullptr;
    }
    if (t.program==module::Id::OtherConfig && state->services->tone)state->services->tone(0);
    if (module::windowProgram(t.program)) detachWindow(pid,*state->services);
    if(c.hostOwner) {
        detachSettingsEmbed(c.hostOwner,pid);
        for(unsigned i=0;i<state->table.extent();++i)if(auto* parent=state->table.at(i))if(parent->id==c.hostOwner && state->contexts[i].hostChild==pid){
            auto& host=state->contexts[i];host.hostChild=0;
            host.hostReply=c.faulted || c.ending || c.result==Action::Rejected?user::Unavailable:c.result==Action::Shutdown?user::Interrupted:c.hostReply;
            if(parent->state==TaskState::WaitingWindow)state->table.wake(i);
            break;
        }
    } else if (module::documentProgram(t.program) || module::settingsClient(t.program)) detachDocument(pid,*state->services);
    if(!t.background && state->services && state->services->gui) {
        state->services->gui->remove(pid);
        if(c.windowSession && !c.hostOwner && failedOpen)state->services->gui->cancelReserve();
    }
    drag::detach(pid);
    if (!syncDetach(slot,t.id)) panic();
    if (!ipcDetach(t.id)) panic();
    if (!sharedDetach(t.id,static_cast<vm::Directory>(c.directory))) panic();
    if (!librariesDetach(t.id,static_cast<vm::Directory>(c.directory))) panic();
    logNumber("VMM FREE id=",t.id); logNumber(" cr3=",reinterpret_cast<uint32_t>(c.directory)); serial("\r\n");
    if (!hal::active()->addressSpaces.destroy(c.directory)) panic();
    if (reclaim(memory::taskOwner(t.id))) {
        serial(c.faulted ? "USER RECLAIM " : "MEM RECLAIM "); serial(module::filename(t.program)); serial("\r\n");
    }
    if (c.windowSession && !release(c.windowSession,Owner::Kernel))panic();
    if (c.projected && !release(c.projected,Owner::Kernel))panic();
    if (c.input && !release(c.input,Owner::Kernel))panic();
    if (!releaseBuffer(c.stack,Owner::Stack) || !releaseBuffer(c.image,Owner::Image)) panic();
    c={};
    if (!state->table.reap(slot) || !state->contexts.releaseEmpty(slot,state->table)) panic();
    if (!applicationExit(pid,status,kind)) panic();
}
// Called with IF clear, including when polling from the PIT handler.
void wakeReady(uint32_t now) {
    for (unsigned i=0;i<state->table.extent();++i) {
        const auto* t=state->table.at(i);
        if (!t) continue;
        auto& c=state->contexts[i];
        if(t->state==TaskState::RunningRemote){
            if(smpUserDone(t->id)&&!state->table.wake(i))panic();
            continue;
        }
        if (t->state==TaskState::WaitingSync) {
            syncPoll(i,t->id,now,state->stopping);
            continue;
        }
        const bool filesRefresh=t->program==module::Id::Manager && !c.launchChild && !modalWaiting(t->id) &&
            gui_backend_file_pending(t->id);
        // A successfully opened child can keep the owner blocked until focus
        // returns. Let it repaint behind Settings without changing focus.
        const bool themeRefresh=(t->state==TaskState::WaitingWindow || t->state==TaskState::WaitingInput) &&
            (!c.launchChild || c.launchStatus==user::Ok) && !c.hostChild && !modalWaiting(t->id) &&
            gui_backend_theme_pending(c.hostOwner?c.hostOwner:t->id);
        const bool pnpRefresh=c.pnpSeen&&c.pnpSeen!=pnpStatus().revision;
        if (((t->state==TaskState::Sleeping || t->state==TaskState::WaitingDisk) && (c.storageWork?c.storageWork->done!=0:(state->stopping || task::due(now,c.deadline)))) ||
            (t->state==TaskState::WaitingIpc && (state->stopping || ipcPending(t->id) ||
                (!c.ipcForever && task::due(now,c.deadline)))) ||
            (t->state==TaskState::WaitingFiles && (state->stopping || fileChangesSince(c.watchSince,c.watchMask) || (!c.ipcForever && task::due(now,c.deadline)))) ||
            (t->state==TaskState::WaitingApp && (state->stopping || applicationCompleted(t->id,c.waitPid) ||
                (!c.ipcForever && task::due(now,c.deadline)))) ||
            (t->state==TaskState::WaitingWindow && !c.hostChild && !modalWaiting(t->id) && !state->opening && state->services->gui && (c.wakeAfterLaunch || state->services->gui->focused(c.hostOwner?c.hostOwner:t->id) || filesRefresh || themeRefresh || pnpRefresh || (c.monitoring && task::due(now,c.refreshDeadline)))) ||
            (t->state==TaskState::WaitingInput && (filesRefresh || themeRefresh || pnpRefresh || (c.monitoring && task::due(now,c.refreshDeadline)) || (c.ready && c.ready()))))
            if (!state->table.wake(i)) panic();
    }
}
// A durable WAL record may be applied after the submitting syscall returns.
// Reserve the same physical domain as ordinary file requests; no device can
// be removed or concurrently mutated while a replay is running.
constexpr unsigned MetadataOwner=0xfffffffeu;
void releaseMetadataDomain(){
    if(!state->storageGate.release(state->metadataMask,MetadataOwner))panic();
    state->metadataMask=0;
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))
        if(t->state==TaskState::WaitingStorage&&state->storageGate.available(state->contexts[i].storageWaitMask,i))state->table.wake(i);
}
void collectMetadata(){
    if(!state->metadataStack||!state->metadataWork.done)return;
    if(state->metadataStack[0]!=Canary||!release(state->metadataStack,Owner::Kernel))panic();
    state->metadataStack=nullptr;
    if(state->metadataResult)++state->metadataErrors;else ++state->metadataRuns;
    releaseMetadataDomain();
}
void pollMetadata(){
    collectMetadata();
    if(state->stopping||state->opening||state->critical||storageBusy()||
       !task::due(hal::ticks(),state->metadataAt))return;
    state->metadataAt=hal::ticks()+10;
    for(unsigned slot=0;slot<BLOCK_SLOTS;++slot){
        if(!block_metadata_pending(slot))continue;
        const auto mask=storageDomains(storageDrive(char('C'+slot)));
        if(!state->storageGate.acquire(mask,MetadataOwner))continue;
        state->metadataMask=mask;state->metadataSlot=slot;
#ifndef OS_IDE_TRACE
        if(block_remote_safe(slot)&&smpCanSchedule()&&hpetActive()){
            constexpr unsigned StackSize=64*1024;
            auto* stack=static_cast<uint32_t*>(allocate(StackSize,Owner::Kernel));
            if(stack){
                stack[0]=Canary;
                state->metadataStack=stack;
                state->metadataWork={[](void* p){auto* s=static_cast<RuntimeState*>(p);
                    s->metadataResult=block_metadata_flush(s->metadataSlot);},state,stack+StackSize/4,mask,0};
                if(smpSubmitStorage(state->metadataWork))return;
                state->metadataStack=nullptr;
                if(!release(stack,Owner::Kernel))panic();
            }
        }
#endif
        // UP/legacy controller fallback: only start on an otherwise idle BSP.
        if(!state->table.ready()){
            if(block_metadata_flush(slot))++state->metadataErrors;else ++state->metadataRuns;
        }
        releaseMetadataDomain();
        return;
    }
}
unsigned next() {
    for (;;) {
        account();
        // Window policy, like composition, must finish with the same snapshot.
        if(state->wmStopping || (state->wmResponse && !state->wmDone)) {
            const auto slot=state->table.dispatchSlot(state->wmSlot);
            if(slot==task::None)panic();state->sliceEnd=hal::ticks()+Quantum;return slot;
        }
        if(state->wmResponse && state->wmDone && state->wmCaller!=task::None) {
            const auto slot=state->table.dispatchSlot(state->wmCaller);
            if(slot==task::None)panic();state->sliceEnd=hal::ticks()+Quantum;return slot;
        }
        // A display plan freezes the window snapshot and shared raster target.
        // Do not run a different client or recursively pump input until commit.
        if(state->displayStopping || (state->displayResponse && !state->displayDone)) {
            const auto slot=state->table.dispatchSlot(state->displaySlot);
            if(slot==task::None)panic();
            state->sliceEnd=hal::ticks()+Quantum;
            return slot;
        }
        if(state->displayResponse && state->displayDone && state->displayCaller!=task::None) {
            const auto slot=state->table.dispatchSlot(state->displayCaller);
            if(slot==task::None)panic();
            state->sliceEnd=hal::ticks()+Quantum;
            return slot;
        }
        // A panel request is a short RPC, not a general scheduler re-entry.
        // Only the service and then its waiting caller may run during it.
        if(state->panelStopping || (state->panelResponse && !state->panelDone)) {
            const auto slot=state->table.dispatchSlot(state->panelSlot);
            if(slot==task::None)panic();
            state->sliceEnd=hal::ticks()+Quantum;
            return slot;
        }
        if(state->panelResponse && state->panelDone && state->panelCaller!=task::None) {
            const auto slot=state->table.dispatchSlot(state->panelCaller);
            if(slot==task::None)panic();
            state->sliceEnd=hal::ticks()+Quantum;
            return slot;
        }
        // End tasks only after synchronous service transactions have committed.
        // Hardware scans run on the ordinary scheduler stack, never in an
        // IRQ or while a WM/display/panel RPC owns a frozen snapshot.
        pollMetadata();
        if(!state->stopping&&!state->opening&&!state->critical&&task::due(hal::ticks(),state->cacheTrimAt)){
            state->cacheTrimAt=hal::ticks()+100;
            if(physicalFreePages()<4096)block_cache_trim(0);
        }
        if(!state->stopping&&!state->opening&&!state->critical)
            pollPlugAndPlay(hal::ticks(),!storageBusy());
        for(unsigned i=0;i<state->table.extent();++i)if(state->table.at(i) && state->contexts[i].ending && endable(i) &&
            !state->storageGate.owned(i) && !state->contexts[i].storageWork && !state->contexts[i].storageCall) {
            state->contexts[i].exitCode=user::Interrupted;
            if(!state->table.terminate(i))panic();
            report("TASK TERMINATE id=",i);reap(i);
        }
        pumpWindows(*state->services);
        if(!state->opening)pumpStorageInput();
        __asm cli
        if (userWindowFocused(*state->services) && windowInputReady() && !state->table.ready()) {
            __asm sti
            continue;
        }
        const uint32_t now=hal::ticks();
        wakeReady(now);
        account();
        const auto slot=state->table.dispatch();
        if (slot!=task::None) {
            state->sliceEnd=now+Quantum;
            __asm sti
            return slot;
        }
        ++state->idles;
        state->idle=true;hal::idle();account();state->idle=false;
    }
}
unsigned dispatch() {
    const auto slot=next();
    auto& c=state->contexts[slot];
    check(c);
    ++state->dispatches;
    if(slot==state->panelSlot && state->table.at(slot)->dispatches==1 && !state->panelResponse && !state->panelStopping)
        state->panelDeadline=hal::ticks()+100;
    if(slot==state->displaySlot && state->table.at(slot)->dispatches==1 && !state->displayResponse && !state->displayStopping)
        state->displayDeadline=hal::ticks()+100;
    if(slot==state->wmSlot && state->table.at(slot)->dispatches==1 && !state->wmResponse && !state->wmStopping)
        state->wmDeadline=hal::ticks()+100;
    if (c.user&&!hal::active()->execution.setKernelStack(reinterpret_cast<uint32_t>(c.stack)+c.kernelBytes))panic();
    hal::active()->execution.switchContext(&state->kernelSp,c.sp,state->kernelFp,c.fp(),c.directory);
    check(c);
    return slot;
}
int callPanel(const Services* api,Bar& bar) {
    using namespace user;
    if(state->panelSlot==task::None || state->panelResponse || state->panelStopping || state->displayResponse || state->wmResponse)return int(Unavailable);
    PanelResponse response{};
    if(!++state->panelToken)++state->panelToken;
    if(bar.managed) {
        MemoryStats st{};appMemory.stats(&st);
        if(st.totalKiB<4096 || !api->display->presentClient)return int(Unavailable);
    }
    PanelRequest q{state->panelToken,bar.mode.width,bar.mode.height,bar.mode.format,
        os::panelClock(),bar.accent,bar.managed?PanelManaged:uint32_t(bar.program),bar.clickX,bar.clickY};
    if(bar.managed){
        q.slots=bar.managed->slots;q.focus=bar.managed->focus;memcpy(q.entries,bar.managed->entries,sizeof q.entries);
        for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))
            for(unsigned j=0;j<PanelSlots;++j)if(bar.managed->owners[j]==t->id)
                q.entries[j].program=state->contexts[i].presentation;
    }
    const auto started=hal_clock_now();
    state->panelRequest=&q;state->panelCommit={};
    state->panelResponse=&response;state->panelDone=false;state->panelDelivered=false;
    state->panelCaller=state->table.current();state->panelDeadline=hal::ticks()+100;
    if(state->table.at(state->panelSlot)->state==TaskState::WaitingPanel && !state->table.wake(state->panelSlot))panic();
    if(state->panelCaller!=task::None)suspend(TaskState::WaitingPanel);
    else while(!state->panelDone) {
        const auto slot=dispatch();
        if(state->table.at(slot)->state==TaskState::Exited)reap(slot);
    }
    recordRpc(0,started);
    state->panelResponse=nullptr;state->panelRequest=nullptr;state->panelCommit={};state->panelCaller=task::None;
    if(response.token!=state->panelToken){serial("PANEL RPC FALLBACK\r\n");return int(Unavailable);}
    const auto& d=*api->display;
    for(unsigned i=0;i<response.count;++i) {
        const auto& c=response.commands[i];
        if(c.kind==PanelFill)d.fill(c.x,c.y,c.w,c.h,c.rgb);
        else d.text(c.x,c.y,c.rgb,c.text);
    }
    return response.result;
}
void stopPanel() {
    if(state->panelSlot==task::None)return;
    if(state->table.current()!=task::None || state->panelResponse)panic();
    state->panelStopping=true;state->panelDeadline=hal::ticks()+100;
    if(state->table.at(state->panelSlot)->state==TaskState::WaitingPanel && !state->table.wake(state->panelSlot))panic();
    while(state->panelSlot!=task::None) {
        const auto slot=dispatch();
        if(state->table.at(slot)->state==TaskState::Exited)reap(slot);
    }
    state->panelStopping=false;
}
bool callDisplay(const user::DisplayRequest& snapshot,user::DisplayResponse& response) {
    if(state->displaySlot==task::None || state->displayResponse || state->displayStopping || state->panelResponse)return false;
    // Existing zero-copy clients assume the display plan observes a stable
    // set of surfaces. Park remote clients before freezing that snapshot.
    smpQuiesce();
    auto q=snapshot;
    if(!++state->displayToken)++state->displayToken;
    q.token=state->displayToken;
    if(!display_server::validRequest(q))return false;
    const auto started=hal_clock_now();
    response.token=0;response.count=0;
    state->displayRequest=&q;state->displayResponse=&response;
    state->displayDone=false;state->displayDelivered=false;
    state->displayCaller=state->table.current();state->displayDeadline=hal::ticks()+100;
    if(state->table.at(state->displaySlot)->state==TaskState::WaitingDisplay && !state->table.wake(state->displaySlot))panic();
    if(state->displayCaller!=task::None)suspend(TaskState::WaitingDisplay);
    else while(!state->displayDone) {
        const auto slot=dispatch();
        if(state->table.at(slot)->state==TaskState::Exited)reap(slot);
    }
    recordRpc(1,started);
    state->displayRequest=nullptr;state->displayResponse=nullptr;state->displayCaller=task::None;
    return response.token==q.token; // validated as a whole in DisplayReply
}
void stopDisplay() {
    if(state->displaySlot==task::None)return;
    if(state->table.current()!=task::None || state->displayResponse)panic();
    state->displayStopping=true;state->displayDeadline=hal::ticks()+100;
    if(state->table.at(state->displaySlot)->state==TaskState::WaitingDisplay && !state->table.wake(state->displaySlot))panic();
    while(state->displaySlot!=task::None) {
        const auto slot=dispatch();
        if(state->table.at(slot)->state==TaskState::Exited)reap(slot);
    }
    state->displayStopping=false;
}
bool callWm(const user::WmRequest& snapshot,user::WmResponse& response) {
    if(state->wmSlot==task::None || state->wmResponse || state->wmStopping || state->panelResponse || state->displayResponse)return false;
    auto q=snapshot;if(!++state->wmToken)++state->wmToken;q.token=state->wmToken;
    if(!wm::requestOK(q))return false;
    const auto started=hal_clock_now();
    response.token=0;state->wmRequest=&q;state->wmResponse=&response;
    state->wmDone=false;state->wmDelivered=false;state->wmCaller=state->table.current();state->wmDeadline=hal::ticks()+100;
    if(state->table.at(state->wmSlot)->state==TaskState::WaitingWm && !state->table.wake(state->wmSlot))panic();
    if(state->wmCaller!=task::None)suspend(TaskState::WaitingWm);
    else while(!state->wmDone) {
        const auto slot=dispatch();if(state->table.at(slot)->state==TaskState::Exited)reap(slot);
    }
    recordRpc(2,started);
    state->wmRequest=nullptr;state->wmResponse=nullptr;state->wmCaller=task::None;
    return response.token==q.token;
}
void stopWm() {
    if(state->wmSlot==task::None)return;
    if(state->table.current()!=task::None || state->wmResponse)panic();
    state->wmStopping=true;state->wmDeadline=hal::ticks()+100;
    if(state->table.at(state->wmSlot)->state==TaskState::WaitingWm && !state->table.wake(state->wmSlot))panic();
    while(state->wmSlot!=task::None){const auto slot=dispatch();if(state->table.at(slot)->state==TaskState::Exited)reap(slot);}
    state->wmStopping=false;
}
Action run(const Services* api,Session& shared) {
    state->services=api;
    state->session=&shared;
    Action deferred=Action::Shell;
    for (;;) {
        const auto slot=dispatch();
        const auto& t=*state->table.at(slot);
        if (t.state==TaskState::WaitingChild) {
            report("TASK WAIT id=",slot);
            serial("MEM RETAIN "); serial(module::filename(t.program)); serial("\r\n");
            return state->contexts[slot].result;
        }
        if (t.state!=TaskState::Exited) continue;
        if (t.background) {
            const bool window=t.windowed;
            reap(slot);
            if (window && state->table.foreground()==task::None && !windowTasks()) return deferred;
            continue;
        }
        if (t.windowed) {
            const auto result=state->contexts[slot].result;reap(slot);
            if(state->table.foreground()==task::None && !windowTasks()) {
                if(result==Action::Shutdown){stopBackgroundTasks(false);return result;}
                return deferred;
            }
            continue;
        }
        const auto result=state->contexts[slot].result;
        reap(slot);
        if(windowTasks()){deferred=result;continue;}
        if (result!=Action::Shutdown) return result;
        if (state->table.foreground()==task::None) {
            stopBackgroundTasks(false);
            return result;
        }
        const auto parent=state->table.foreground();
        state->contexts[parent].result=Action::Shutdown;
        if (!state->table.wake(parent)) panic();
    }
}
}

bool initTasks() {
    auto* storage=allocate(sizeof(RuntimeState),Owner::Kernel);
    if (!storage) return false;
    auto* initialized=new (storage) RuntimeState{};
    initialized->fpMode=hal::active()->execution.initializeFp(initialized->initialFp);
    initialized->accountClock=hal_clock_now();state=initialized;
    storageHooks(storageEnter,storageLeave);
    hal::active()->execution.initializeUser();
    serial("USER READY GDT TSS INT80 IOPL=0\r\n");
    logNumber("SCHED READY quantumTicks=",Quantum);
    logNumber(" fpMode=",state->fpMode); serial("\r\n");
    return true;
}
unsigned currentTaskSlot(){return state?state->table.current():task::None;}
uint32_t currentTask() {
    if (!state) return 0;
    const auto* t=state->table.at(state->table.current());
    return t ? t->id : 0;
}
void observePnp(uint32_t revision){
    if(!state)return;
    const auto slot=state->table.current();
    if(slot!=task::None&&state->table.at(slot)->program==module::Id::DeviceManager)
        state->contexts[slot].pnpSeen=revision;
}
bool dismissApplications(){
    if(!state)return false;
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i)){
        if(t->program==module::Id::AppManager){
            for(unsigned j=0;j<state->table.extent();++j)if(auto* child=state->table.at(j))
                if(modalOwner(child->id)==t->id)requestWindowClose(child->id);
            requestWindowClose(t->id);serial("APP MENU TOGGLE CLOSE\r\n");return true;
        }
    }
    // A desktop dispatch may still be loading the independent launcher.
    // Do not create another broker or display an allocation error.
    if(state->opening)for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i)){
        const auto* s=state->contexts[i].windowSession;
        if(t->program==module::Id::Manager&&s&&s->desktop.command==K_START)return true;
    }
    return false;
}
const TaskRuntime runtime={{currentTask,list,launchAndWait,startBackground,startWindow,waitWindow,taskSnapshot,terminateTask,monitorTask,windowOwner},run,critical,taskLog,callPanel,stopPanel,callDisplay,stopDisplay,callWm,stopWm,startManaged,refreshTaskMonitor,pendingInput,storageBusy,dismissApplications};

bool monitorFiles(unsigned mode){
    auto& c=state->contexts[state->table.current()];
#ifdef OS_UI_METRICS
    if(c.fastFrame!=(mode==2))serial(mode==2?"UI TIMER START\r\n":"UI TIMER STOP\r\n");
#endif
    c.fastFrame=mode==2;
    return monitorTask(mode!=0);
}

// Runs after IRQ0 acknowledgement and before IRETD. Only interrupted
// instructions in the current task's loaded image are eligible. Kernel,
// resident libraries/drivers and protected callbacks must complete first.
void timerPreempt(uint32_t eip,uint32_t ticks,uint32_t cs) {
    if (!state) return;
    const auto slot=state->table.current();
    account();
    if(slot==task::None || !task::due(ticks,state->sliceEnd))return;
    auto& c=state->contexts[slot];
    if(slot==state->panelSlot && (cs&3)==3 && task::due(ticks,state->panelDeadline)) {
        serial("PANEL TIMEOUT\r\n");c.faulted=true;c.exitCode=user::Timeout;
        suspend(TaskState::Exited);return;
    }
    if(slot==state->displaySlot && (cs&3)==3 && task::due(ticks,state->displayDeadline)) {
        serial("DISPLAY TIMEOUT\r\n");c.faulted=true;c.exitCode=user::Timeout;
        suspend(TaskState::Exited);return;
    }
    if(slot==state->wmSlot && (cs&3)==3 && task::due(ticks,state->wmDeadline)) {
        serial("WINMGR TIMEOUT\r\n");c.faulted=true;c.exitCode=user::Timeout;
        suspend(TaskState::Exited);return;
    }
    const uint32_t base=vm::ImageBase;
    // GUI tasks yield at the event boundary. Never switch a trusted GUI
    // client halfway through a shared GDI target or filesystem transaction.
    if (state->critical || (!c.user && !state->table.at(slot)->background && state->services && state->services->gui && state->services->gui->owns(currentTask())) ||
        (c.user ? (cs&3)!=3 : eip-base>=c.imageBytes)) {
        ++state->deferred;
        return;
    }
    wakeReady(ticks);
    // The compositor also needs CPU when the only runnable client is busy.
    const bool input=userWindowFocused(*state->services) && windowInputReady();
    if (!state->table.preempt(input || state->stopping)) {
        state->sliceEnd=ticks+Quantum;
        return;
    }
    ++state->preemptions;
    // The ISR's complete saved frame stays on the outgoing stack. When
    // selected again it returns here, then interrupt_dispatch, then IRETD.
    switchOut(slot);
}

bool remoteUserSlice(UserFrame& frame,uint32_t& address){
    if(!smpCanSchedule()||!state||state->stopping||state->critical||state->opening||
        state->panelResponse||state->displayResponse||state->wmResponse||!state->table.ready())return false;
    const auto slot=state->table.current();
    if(slot==task::None||slot==state->panelSlot||slot==state->displaySlot||slot==state->wmSlot)return false;
    auto& c=state->contexts[slot];const auto pid=currentTask();
    UserContext ctx{};
    if(!c.user||c.ending||!userContext(ctx)||!smpSubmitUser(pid,frame,reinterpret_cast<uint32_t>(c.directory),state->fpMode,ctx.caps))return false;
    suspend(TaskState::RunningRemote);
    uint32_t elapsed=0;
    if(!smpCollectUser(pid,frame,address,elapsed))panic();
    if(frame.vector==SmpTimerVector){if(!state->table.noteRemotePreempt(slot))panic();++state->preemptions;}
    charge(elapsed,c.cpuTicks,c.cpuFraction);
    return true;
}
void schedulerCpuTicks(uint32_t& wall,uint32_t& busy){
    const auto flags=hal::irqSave();account();wall=state->wallTicks;busy=state->busyTicks;hal::irqRestore(flags);
}

uint32_t modalOwner(uint32_t child){auto* d=modalFor(child,true);return d?d->windowOwner:0;}
uint32_t runModal(const user::ModalRequest& request,user::ModalResponse& response){
    using namespace user;
    const auto owner=currentTask(), visualOwner=windowOwner();const auto* gui=state->services->gui;
    if(!owner || !gui || modalFor(owner,false) || modalFor(owner,true))return Denied;
    if(!gui->count() && state->table.current()==state->table.foreground())return Unavailable;
    if(!gui->focused(visualOwner))return Denied;
    if(state->opening)return Busy;
    if(userStopping())return Interrupted;
    if(!taskSlotAvailable())return TaskLimit;
    if(gui->count()>=window::Capacity)return WindowLimit;
    unsigned i=0;while(i<window::Capacity && dialogs[i])++i;if(i==window::Capacity)return Busy;
    auto* link=static_cast<ModalLink*>(allocate(sizeof(ModalLink),Owner::Kernel));if(!link)return OutOfMemory;
    new(link) ModalLink{};link->owner=owner;link->windowOwner=visualOwner;link->request=request;
    link->request.width=state->session->mode.width;link->request.height=state->session->mode.height;
    const auto child=launchDialogProgram();
    if(!child || failed(child)){release(link,Owner::Kernel);return child?child:Unavailable;}
    link->child=child;dialogs[i]=link;state->opening=child;
    logNumber("MODAL OPEN owner=",owner);logNumber(" child=",child);serial("\r\n");
    do{suspend(TaskState::WaitingWindow);}while(!link->done);
    response=link->response;const auto rc=link->error;dialogs[i]=nullptr;release(link,Owner::Kernel);
    logNumber("MODAL COMPLETE owner=",owner);serial("\r\n");return rc;
}
uint32_t readModal(user::ModalRequest& request){
    auto* d=modalFor(currentTask(),true);if(!d)return user::Denied;
    request=d->request;return user::Ok;
}
uint32_t replyModal(const user::ModalResponse& response){
    auto* d=modalFor(currentTask(),true);if(!d || d->replied)return user::Denied;
    d->response=response;d->replied=true;return user::Ok;
}
bool windowLauncher() {return canLaunchWindow();}
uint32_t startExternalWindow(const Path& program,const Path& document,bool transient) {
    using namespace user;
    if(!canLaunchWindow())return Denied;
    if(state->services->gui->count()>=window::Capacity)return WindowLimit;
        // Hold the filesystem guard across launch and registry persistence. A
    // newly loaded child cannot run before its launch transaction is ready.
    storageCall(true);
    if(!acquireStorageGuard()){storageCall(false);return Busy;}
    const auto pid=launchExternal(program,document);
    if(pid && !failed(pid)){
        state->opening=pid;
        const auto& old=appRegistrySnapshot();
        if(app::registry::validPath(program)&&!app::registry::contains(old.text,program)){
            auto* next=static_cast<AppRegistrySnapshot*>(allocateBuffer(sizeof(AppRegistrySnapshot),Owner::Kernel));
            uint32_t rc=OutOfMemory;
            if(next){
                memset(next,0,sizeof *next);next->revision=old.revision;
                rc=app::registry::update(old.text,program,true,next->text)?saveAppRegistry(*next):Unavailable;
                releaseBuffer(next,Owner::Kernel);
            }
            serial(rc==Ok?"APP AUTO REGISTER OK\r\n":"APP AUTO REGISTER FAILED\r\n");
        }
    }
    releaseStorageGuard();storageCall(false);
    if(!pid || pid>=0x80000000u)return pid?pid:Unavailable;
    // A desktop dispatch needs to finish after the new window opens,
    // even though focus has moved to that window. Normal Files launchers
    // still sleep until the user returns focus to them.
    return awaitWindow(pid,transient);
}
uint32_t windowOwner() {
    const auto slot=state->table.current();
    return slot!=task::None && state->contexts[slot].hostOwner?state->contexts[slot].hostOwner:currentTask();
}
uint32_t settingsHosted() {
    const auto slot=state->table.current();
    return slot!=task::None && state->contexts[slot].hostOwner?state->contexts[slot].hostIndex:user::Invalid;
}
uint32_t selectSettingsPage(unsigned index) {
    const auto slot=state->table.current();
    if(slot==task::None || !state->contexts[slot].hostOwner || index>=16)return user::Denied;
    state->contexts[slot].hostReply=index+1;return user::Ok;
}
uint32_t embedSettingsProvider(module::Id id,unsigned index) {
    using namespace user;
    const auto slot=state->table.current();const auto* t=state->table.at(slot);
    if(!t || t->program!=module::Id::Settings || !module::settingsProvider(id) || index>=16)return Denied;
    auto& host=state->contexts[slot];const auto* gui=state->services->gui;
    if(!gui || !gui->focused(t->id) || host.hostChild || (state->opening && state->opening!=t->id) || !prepareSettingsEmbed(t->id))return Busy;
    // The registered host may embed its first provider before its first paint.
    // Complete only its own opening transaction; never clear another launch.
    if(state->opening==t->id)windowOpened();
    auto s=host.windowSession?*host.windowSession:*state->session;
    s.prefs=state->session->prefs;s.caller=Action::Settings;s.browser={};
    const auto pid=launchWindow(s,id);if(!pid || failed(pid))return pid?pid:Unavailable;
    for(unsigned i=0;i<state->table.extent();++i)if(auto* child=state->table.at(i))if(child->id==pid){
        auto& c=state->contexts[i];c.hostOwner=t->id;c.hostIndex=index;
        host.hostChild=pid;host.hostReply=Unavailable;
        logNumber("SETTINGS EMBED host=",t->id);logNumber(" provider=",pid);serial("\r\n");
        suspend(TaskState::WaitingWindow);return host.hostReply;
    }
    return Unavailable;
}
void windowOpened() {
    if(state->opening!=currentTask())return;
    for(unsigned i=0;i<state->table.extent();++i)if(state->table.at(i) && state->contexts[i].launchChild==state->opening)
        state->contexts[i].launchStatus=user::Ok;
    state->opening=0;
}
void windowLaunchFailure(uint32_t rc){
    if(state->opening==currentTask() && user::failed(rc))state->contexts[state->table.current()].launchStatus=rc;
}
uint32_t startDocumentWindow(module::Id id,bool fresh,bool transient) {
    const auto slot=state->table.current();
    if(!canLaunchWindow() || (id!=module::Id::Editor && !module::settingsClient(id) &&
       (!fresh || (id!=module::Id::Manager && id!=module::Id::Syscall))))return user::Denied;
    auto s=state->contexts[slot].windowSession?*state->contexts[slot].windowSession:*state->session;
    s.caller=Action::Files;s.prefs=state->session->prefs;
    if(fresh){s.browser={};s.viewOnly=false;}
    return startManagedImpl(id,s,transient);
}
uint32_t startSearchWindow(const Path& scope){
    using namespace user;
    if(!canLaunchWindow())return Denied;
    const auto pid=launchApplication(module::Id::Search,AppDetached,scope.drive()?scope.text():nullptr,
        scope.drive()?uint32_t(strlen(scope.text())+1):0);
    if(!pid||failed(pid))return pid?pid:Unavailable;
    // The initiating desktop host can disappear immediately after launch.
    // Ordinary Files clients also stay available during the independent scan.
    return awaitWindow(pid,true);
}
uint32_t revealSearchResult(const Path& path,bool directory){
    using namespace user;
    const auto* t=state->table.at(state->table.current());const auto* gui=state->services->gui;
    if(!t||t->program!=module::Id::Search||!gui||!gui->owns(t->id)||!gui->focused(t->id)||!state->session->mode.width)return Denied;
    auto s=*state->session;s.caller=Action::Files;s.browser={};s.viewOnly=false;s.openAssociated=false;s.notice=nullptr;
    if(directory)s.browser.directory=path;
    else {if(path.child("..",s.browser.directory)!=Error::ok)return BadArgument;s.browser.selected=path;}
    // Search must keep processing its cursor when Files receives focus.
    return startManagedImpl(module::Id::Manager,s,true);
}
uint32_t startApplicationMenu(){
    using namespace user;if(!canLaunchWindow())return Denied;
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))
        if(t->program==module::Id::AppManager){requestWindowClose(t->id);return Ok;}
    const auto pid=launchApplication(module::Id::AppManager,AppDetached,nullptr,0);
    if(!pid||failed(pid))return pid?pid:Unavailable;return awaitWindow(pid,true);
}
uint32_t launchRegisteredApp(const Path& path){
    using namespace user;if(!canLaunchWindow())return Denied;
    const auto id=app::file_open::installed(path);
    if(module::location(id)==module::Folder::APPS){
        if(id==module::Id::Search)return startSearchWindow(Path{});
        if(id!=module::Id::Manager&&id!=module::Id::Editor&&id!=module::Id::Settings)return Denied;
        auto s=*state->session;s.caller=app::Action::Files;s.browser={};s.notice=nullptr;s.viewOnly=false;s.openAssociated=false;
        return startManagedImpl(id,s,true);
    }
    return app::file_open::portable(path)?startExternalWindow(path,Path{},true):Denied;
}
uint32_t launchSettingsProvider(module::Id id) {
    using namespace user;
    const auto slot=state->table.current();
    auto* t=state->table.at(slot);
    if(!t || !module::settingsProvider(id))return Denied;
    auto* gui=state->services->gui;
    if(gui && gui->owns(t->id)) {
        if(!gui->focused(t->id) || !state->session->mode.width)return Denied;
        auto s=state->contexts[slot].windowSession?*state->contexts[slot].windowSession:*state->session;
        s.prefs=state->session->prefs;s.caller=Action::Files;s.browser={};
        return startManaged(id,s);
    }
    if(slot!=state->table.foreground() || (t->program!=module::Id::Settings && t->program!=module::Id::Manager))return Denied;
    state->session->launchModule=id;
    auto result=launchAndWait(Action::Launch);
    if(result==Action::Shutdown)return Interrupted;
    return result==Action::Rejected?Unavailable:Ok;
}
void updatePreferences(const Preferences& p) {
    state->session->prefs=p;
    for(unsigned i=0;i<state->table.extent();++i)if(state->table.at(i)){auto& c=state->contexts[i];if(c.windowSession)c.windowSession->prefs=p;}
}
namespace {
Projected* projection() {
    const auto slot=state->table.current();
    return slot==task::None?nullptr:state->contexts[slot].projected;
}
ConsoleView projectedView(const GuiWindow& win) {
    const auto r=win.frame;
    int cw=(r.w-6)/80,ch=(r.h-34)/25;
    if(cw>8)cw=8;if(ch>16)ch=16;
    return {r.x+(r.w-80*cw)/2,r.y+28+(r.h-28-25*ch)/2,cw,ch,80,25,0,0};
}
void paintProjection(Projected& p,const Services& a) {
    windowCursor(false);gui_backend_begin_color(&p.win,0x182c44);
    const auto v=projectedView(p.win);const auto& d=*a.display;
    d.console(&v,1);
    for(int y=0;y<25;++y)for(int x=0;x<80;) {
        char buf[81];unsigned attr=p.cells[y*80+x]>>8;int n=0;
        while(x+n<80 && (p.cells[y*80+x+n]>>8)==attr){buf[n]=char(p.cells[y*80+x+n]&255);++n;}
        buf[n]=0;d.screen(x,y,n,attr,buf);x+=n;
    }
    d.present();d.console(nullptr,0);a.gui->present(&p.win);p.dirty=false;
}
}
bool taskMetadata(uint32_t pid,user::ApplicationMetadataResult& result){return queryTaskMetadata(pid,result);}
bool projectedConsole(){return projection()!=nullptr;}
bool projectedField(int x,int y,int n,unsigned attr,const char* text) {
    auto* p=projection();if(!p)return false;
    for(int i=0;i<n;++i) {
        auto& cell=p->cells[y*80+x+i];const uint16_t value=uint16_t((attr<<8)|(*text?uint8_t(*text++):' '));
        if(cell!=value){cell=value;p->dirty=true;}
    }
    return true;
}
int projectedEvent(Pointer* out) {
    auto* p=projection();const auto& a=*state->services;
    if(!p)return a.event(out);
    for(;;) {
        if(p->dirty)paintProjection(*p,a);
        Pointer pointer{};const int k=a.event(&pointer);
        if(k==K_WINDOW_REFRESH)continue;
        const int op=a.gui->input(&p->win,k,&pointer);
        if(op==GUI_CLOSE)return K_ESC;
        if(op==GUI_MOVED && p->win.cached)continue;
        if(op==GUI_RESIZED || op==GUI_MOVED || op==GUI_MAXIMIZED || op==GUI_RESTORED){p->dirty=true;continue;}
        if(op!=GUI_PASS)continue;
        if(k==K_POINTER){
            const auto v=projectedView(p->win);pointer.column=pointer.row=-1;
            if(pointer.x>=v.x && pointer.x<v.x+80*v.cellWidth && pointer.y>=v.y && pointer.y<v.y+25*v.cellHeight){
                pointer.column=(pointer.x-v.x)/v.cellWidth;pointer.row=(pointer.y-v.y)/v.cellHeight;
            }
            if(!out)continue;
        }
        if(out)*out=pointer;
        return k;
    }
}
bool taskSlotAvailable() { return state && state->table.size()<task::Capacity; }
uint32_t connectService(module::Id id) {
    using namespace user;
    if(!state || userStopping())return Interrupted;
    if(!module::lazyService(id))return Denied;
    for(unsigned i=0;i<state->table.extent();++i)if(const auto* t=state->table.at(i))
        if(t->program==id && t->state!=TaskState::Exited)return t->id;
    // Reserve the storage transaction across stat + read + image creation.
    // Other callers can retry without waiting on a partially started service.
    // No per-caller flag can be abandoned if that caller is terminated.
    if(storageBusy())return Busy;
    if(!taskSlotAvailable())return TaskLimit;
    storageCall(true);
    if(!storageEnter()){storageCall(false);return Busy;}
    const auto pid=launchSystemService(id);
    storageLeave();
    storageCall(false);
    return pid;
}
uint32_t createTask(module::Id id,uint8_t* image,uint32_t bytes,Code entry,Session* windowSession) {
    const bool background=module::backgroundProgram(id),user=module::userProgram(id);
    const bool panel=module::panelProgram(id),display=module::displayProgram(id),manager=module::wmProgram(id);
    if((panel && state->panelSlot!=task::None) || (display && state->displaySlot!=task::None) || (manager && state->wmSlot!=task::None))return 0;
    const unsigned kernelBytes=user ? (background && !module::fileOpsProgram(id) && id!=module::Id::Preview ? ((module::windowProgram(id)||id==module::Id::FileInfo)?WindowKernelBytes:UserKernelBytes) : ForeKernelBytes) : 0;
    const unsigned bytesStack=(panel || display || manager)?24*1024:user ? StackBytes+kernelBytes-UserKernelBytes : StackBytes;
    auto* stack=static_cast<uint32_t*>(allocateBuffer(bytesStack,Owner::Stack));
    if (!stack) return false;
    auto dir=hal::active()->addressSpaces.create(image,bytes,module::word(image,module::WritableRva),stack,bytesStack,kernelBytes);
    if (!dir) { releaseBuffer(stack,Owner::Stack); return false; }
    const auto vacant=state->table.vacant();
    if(!state->contexts.ensure(vacant)){hal::active()->addressSpaces.destroy(dir);releaseBuffer(stack,Owner::Stack);return 0;}
    const auto slot=state->table.create(id,bytesStack-kernelBytes,background,reinterpret_cast<uint32_t>(dir),user ? 3 : 0,windowSession!=nullptr || module::windowProgram(id));
    if (slot==task::None) {
        if(!state->contexts.releaseEmpty(vacant,state->table))panic();
        hal::active()->addressSpaces.destroy(dir);
        releaseBuffer(stack,Owner::Stack);
        return false;
    }
    for (unsigned i=0;i<GuardWords;++i) stack[i]=Canary;
    uint32_t* sp=stack+(user ? kernelBytes : bytesStack)/4-11;
    sp[8]=0x202;
    sp[9]=reinterpret_cast<uint32_t>(&begin);
    auto& c=state->contexts[slot];
    c={};c.image=image;c.entry=entry;c.stack=stack;c.sp=user?sp:reinterpret_cast<uint32_t*>(vm::StackBase+bytesStack-44);
    c.imageBytes=bytes;c.stackBytes=bytesStack;c.kernelBytes=kernelBytes;c.directory=dir;c.windowSession=windowSession;c.user=user;
    c.presentation=uint32_t(id);
    module::PortableMetadata meta{};
    if(id==module::Id::External && module::portableMetadata(image,bytes,meta) && meta.art>=0)c.presentation=uint32_t(module::presentedIcon(id,meta.art));
    memcpy(c.fp(),state->initialFp,FpBytes);
    if(panel){state->panelSlot=slot;state->panelDraws=state->panelHits=0;state->panelShellSurfaces=state->panelManagedSurfaces=state->panelProjectedSurfaces=0;}
    if(display){state->displaySlot=slot;state->displayJobs=state->displayBlits=state->displayRejected=0;}
    if(manager){state->wmSlot=slot;state->wmPlaces=state->wmRoutes=state->wmGeometry=state->wmRejected=0;}
    const auto& t=*state->table.at(slot);
    logNumber("TASK CREATE id=",t.id);
    logNumber(" parent=",t.parent);
    logNumber(" stack=",reinterpret_cast<uint32_t>(stack));
    logNumber(" bytes=",bytesStack);
    serial(" "); serial(module::filename(id)); serial("\r\n");
    logNumber("VMM MAP id=",t.id); logNumber(" cr3=",reinterpret_cast<uint32_t>(dir));
    logNumber(" imageVA=",vm::ImageBase); logNumber(" stackVA=",vm::StackBase); serial("\r\n");
    return t.id;
}
namespace {
uint32_t capabilities(unsigned slot) {
    const auto* t=state->table.at(slot);
    if (!t || !state->contexts[slot].user || t->state==TaskState::Exited) return 0;
    return user::programCapabilities(t->program,slot==state->table.foreground() || (t->windowed && (module::settingsClient(t->program) || t->program==module::Id::Syscall)));
}
}
bool userContext(UserContext& out) {
    const auto slot=state ? state->table.current() : task::None;
    if (slot==task::None || !state->contexts[slot].user) return false;
    auto& c=state->contexts[slot];
    if (!c.entered) {
        c.entered=true;
        logNumber("USER CALL id=",currentTask()); serial(" cpl=3\r\n");
    }
    out={state->services,c.windowSession?c.windowSession:state->session,state->table.at(slot)->program,capabilities(slot)};
    return true;
}
bool userTarget(uint32_t owner,uint32_t capability) {
    if (!state || !owner) return false;
    for (unsigned i=0;i<state->table.extent();++i) {
        const auto* t=state->table.at(i);
        if (t && t->id==owner && t->privilege==3)
            return (capabilities(i)&capability)==capability;
    }
    return false;
}
__declspec(noreturn) void userExit(uint32_t status) {
    const auto slot=state->table.current();
    if (!state->table.at(slot)->background) {
        if(module::documentProgram(state->table.at(slot)->program)) {
            const auto a=static_cast<Action>(status);
            state->contexts[slot].result=a==Action::Shutdown || a==Action::Files || a==Action::Home || a==Action::Shell ? a : Action::Rejected;
        } else if(module::systemProgram(state->table.at(slot)->program)) {
            const auto program=state->table.at(slot)->program;
            const auto a=static_cast<Action>(status);
            const bool allowed=a==Action::Shutdown ||
                (module::settingsClient(program) ? a==returnFromApp(state->contexts[slot].windowSession?*state->contexts[slot].windowSession:*state->session) :
                    a==Action::Files || a==Action::Edit || a==Action::Settings || a==Action::Shell ||
                    (a==Action::Launch && state->session->launchModule==module::Id::Syscall) ||
                    (program==module::Id::Desktop && a==Action::Text));
            state->contexts[slot].result=allowed?a:Action::Rejected;
        } else state->contexts[slot].result=status==1 ? Action::Shutdown :
            returnFromApp(state->contexts[slot].windowSession?*state->contexts[slot].windowSession:*state->session);
    } else state->contexts[slot].exitCode=status;
    suspend(TaskState::Exited);
    panic();
}
bool canRequestPower(){
    const auto slot=state->table.current();const auto& c=state->contexts[slot];
    for(unsigned i=0;i<state->table.extent();++i)if(auto* t=state->table.at(i))
        if(t->windowed&&i!=slot&&t->id!=c.hostOwner)return false;
    return true;
}
bool userSleep(uint32_t ticks) { return pause(ticks); }
bool userStopping() { return state->stopping; }
bool storageCancellationRequested(){
    if(!state)return true;const auto slot=state->table.current();
    return state->stopping||(slot!=task::None&&state->contexts[slot].ending);
}
bool storageTransactionYield(){
    if(!state||state->critical)return false;
    const auto slot=state->table.current();
    if(slot==task::None||!state->contexts[slot].storageCall||
       state->storageGate.owned(slot)||state->contexts[slot].storageWork)return false;
    // Unlike userSleep this also works during shutdown, so aborting owners
    // can drain their banks instead of waiting for each other forever.
    state->contexts[slot].deadline=hal::ticks()+1;
    suspend(state->stopping?TaskState::Ready:TaskState::Sleeping);
    return true;
}
void storageCall(bool enter){
    const auto slot=state->table.current();auto& c=state->contexts[slot];
    c.storageCall=enter;
    // An accepted termination request must not discard the caller's stack
    // while FatFs has a live transaction. Honor it at the syscall boundary.
    if(!enter && c.ending)suspend(TaskState::Ready);
}
bool acquireStorageGuard(){return storageEnter();}
void storageLoaderCritical(bool enter){critical(enter);}
void releaseStorageGuard(){storageLeave();}
bool runStorageWork(char drive,void(*run)(void*),void* context){
#ifdef OS_IDE_TRACE
    return false;
#else
    if(!state||drive<'C'||drive>'Z'||!block_remote_safe(drive-'C')||!smpCanSchedule()||!hpetActive()||
       state->stopping||state->critical||state->opening||state->panelResponse||state->displayResponse||state->wmResponse)return false;
    const auto slot=state->table.current();
    if(slot==task::None||!state->contexts[slot].storageCall||state->storageGate.owned(slot))return false;
    const auto drives=storageDrive(drive);
    if(!storageEnter(drives))return false;
    constexpr unsigned StackSize=64*1024;
    auto* stack=static_cast<uint32_t*>(allocate(StackSize,Owner::Kernel));
    if(!stack){++state->storageFallback;storageLeave(drives);return false;}
    stack[0]=Canary;
    StorageWork work{run,context,stack+StackSize/4,storageDomains(drives),0};
    if(!smpSubmitStorage(work)){
        ++state->storageFallback;release(stack,Owner::Kernel);storageLeave(drives);return false;
    }
    auto& c=state->contexts[slot];c.storageWork=&work;
    while(!work.done)suspend(TaskState::WaitingDisk);
    c.storageWork=nullptr;
    if(stack[0]!=Canary||!release(stack,Owner::Kernel))panic();
    ++state->storageRemote;storageLeave(drives);return true;
#endif
}
bool runCacheWork(void(*run)(void*),void* context){
#ifdef OS_IDE_TRACE
    return false;
#else
    if(!state||!smpCanSchedule()||state->stopping||state->critical||state->opening||
       state->panelResponse||state->displayResponse||state->wmResponse)return false;
    const auto slot=state->table.current();
    if(slot==task::None||!state->contexts[slot].storageCall||state->storageGate.owned(slot))return false;
    constexpr unsigned StackSize=8*1024;
    auto* stack=static_cast<uint32_t*>(allocate(StackSize,Owner::Kernel));
    if(!stack)return false;
    stack[0]=Canary;
    StorageWork work{run,context,stack+StackSize/4,0,0};
    if(!smpSubmitStorage(work)){release(stack,Owner::Kernel);return false;}
    auto& c=state->contexts[slot];c.storageWork=&work;++state->cacheActive;
    while(!work.done)suspend(TaskState::WaitingDisk);
    c.storageWork=nullptr;--state->cacheActive;++state->cacheRemote;
    if(stack[0]!=Canary||!release(stack,Owner::Kernel))panic();
    return true;
#endif
}
// Raw block request worker. Unlike runStorageWork, the caller already owns
// the physical domain (possibly a WAL publication). Keep that reservation
// and the syscall stack until the AP reports completion, including on exit.
extern "C" int storage_block_dispatch(unsigned domain,void(*run)(void*),void* context){
#ifdef OS_IDE_TRACE
    return 0;
#else
    if(domain>=32||smpStorageDomains()||!state||!smpCanSchedule()||!hpetActive()||
       state->stopping||state->critical||state->opening||state->panelResponse||
       state->displayResponse||state->wmResponse)return 0;
    const auto slot=state->table.current();
    const uint32_t mask=1u<<domain;
    if(slot==task::None||!(state->storageGate.owned(slot)&mask))return 0;
    auto& c=state->contexts[slot];
    if(!c.storageCall||c.storageWork)return 0;
    constexpr unsigned StackSize=16*1024;
    auto* stack=static_cast<uint32_t*>(allocate(StackSize,Owner::Kernel));
    if(!stack)return 0;
    stack[0]=Canary;
    StorageWork work{run,context,stack+StackSize/4,mask,0};
    if(!smpSubmitStorage(work)){release(stack,Owner::Kernel);return 0;}
    c.storageWork=&work;
    while(!work.done)suspend(TaskState::WaitingDisk);
    c.storageWork=nullptr;
    if(stack[0]!=Canary||!release(stack,Owner::Kernel))panic();
    return 1;
#endif
}
extern "C" void storage_checkpoint(int waiting){
    if(smpStorageDomains())return;
    if(!state || !storageBusy() || state->critical || state->opening ||
       state->panelResponse || state->displayResponse || state->wmResponse)return;
    const auto slot=state->table.current();
    if(slot==task::None || !state->storageGate.owned(slot) || !state->contexts[slot].storageCall)return;
    const auto now=hal::ticks();if(!task::due(now,state->sliceEnd))return;
    if(!state->diskYields){logNumber("DISK COOPERATIVE pid=",currentTask());serial("\r\n");}
    ++state->diskYields;
    if(waiting){++state->diskSleeps;state->contexts[slot].deadline=now+1;suspend(TaskState::WaitingDisk);}
    else suspend(TaskState::Ready);
}
bool panelDrawActive() {
    return state && state->table.current()==state->panelSlot && state->panelResponse &&
        state->panelRequest && state->panelDelivered && !state->panelDone && state->panelRequest->x<0;
}
bool systemLegacyDraw() {if(state->shellSurface.token)return false;++state->shellSurface.legacy;return true;}
uint32_t systemSurfaceCall(const UserContext& ctx,user::Call call,uint32_t window,uint32_t token,const user::SurfaceSubmitRequest* r,user::SurfaceView* out) {
    using namespace user;
    const bool panel=ctx.program==module::Id::Taskbar;
    if(panel?window!=SurfacePanel || !panelDrawActive():ctx.program!=module::Id::Desktop || window!=SurfaceDesktop)return Denied;
    auto& l=panel?state->panelSurface:state->shellSurface;
    if(panel && state->panelCommit.token)return Busy;
    if(call==Call::SurfaceRelease)return releaseSurface(l,token);
    const auto& a=*ctx.services;
    const auto mode=ctx.session->mode;
    if(panel && (state->panelRequest->width!=mode.width || state->panelRequest->height!=mode.height ||
       state->panelRequest->format!=mode.format))return Unavailable;
    const desktop::Layout layout(mode);
    if(mode.format!=PIXEL_XRGB8888 || !a.display->presentClient || layout.barY<=0)return Unavailable;
    const GdiRect bounds=panel?GdiRect{0,layout.barY,layout.width,layout.height-layout.barY}:GdiRect{0,0,layout.width,layout.barY};
    if(call==Call::SurfaceAcquire)return acquireSurfaceBuffer(l,bounds.w,bounds.h,true,false,*out);
    if(!panel)return presentScreenSurface(l,a,bounds,*r);
    if(!l.token || r->token!=l.token)return Denied;
    if(!surface::damage(*r,l.width,l.height) || !surface::full(*r) || r->width!=unsigned(bounds.w) || r->height!=unsigned(bounds.h))return BadArgument;
    state->panelCommit=*r;return Ok;
}
uint32_t panelReceive(user::PanelRequest& out) {
    using namespace user;
    if(state->table.current()!=state->panelSlot)return Denied;
    if(state->panelStopping)return Interrupted;
    if(!state->panelResponse || state->panelDone)suspend(TaskState::WaitingPanel);
    if(state->panelStopping)return Interrupted;
    if(!state->panelResponse || state->panelDone || state->panelDelivered)return Busy;
    out=*state->panelRequest;state->panelDelivered=true;return Ok;
}
uint32_t panelReply(const user::PanelResponse& value) {
    using namespace user;
    if(state->table.current()!=state->panelSlot || !state->panelResponse || state->panelDone || !state->panelDelivered)return Denied;
    const auto& q=*state->panelRequest;
    if(!panel::valid(q,value) || value.surfaceToken!=state->panelCommit.token)return BadArgument;
    if(value.surfaceToken) {
        const desktop::Layout layout({q.width,q.height,q.format});
        const auto rc=presentScreenSurface(state->panelSurface,*state->services,{0,layout.barY,layout.width,layout.height-layout.barY},state->panelCommit);
        if(rc!=Ok)return rc;
        if(q.program==PanelManaged)++state->panelManagedSurfaces;
        else if(q.program==uint32_t(Action::Shell))++state->panelShellSurfaces;
        else ++state->panelProjectedSurfaces;
    } else if(q.x<0)++state->panelSurface.legacy;
    *state->panelResponse=value;
    if(q.x<0)++state->panelDraws;else ++state->panelHits;
    panelComplete();
    suspend(TaskState::WaitingPanel);
    return state->panelStopping?Interrupted:Ok;
}
uint32_t displayReceive(user::DisplayRequest& out) {
    using namespace user;
    if(state->table.current()!=state->displaySlot)return Denied;
    if(state->displayStopping)return Interrupted;
    if(!state->displayResponse || state->displayDone)suspend(TaskState::WaitingDisplay);
    if(state->displayStopping)return Interrupted;
    if(!state->displayRequest || state->displayDone || state->displayDelivered)return Busy;
    out=*state->displayRequest;state->displayDelivered=true;return Ok;
}
uint32_t displayReply(const user::DisplayResponse& value) {
    using namespace user;
    if(state->table.current()!=state->displaySlot || !state->displayRequest || !state->displayResponse ||
       state->displayDone || !state->displayDelivered)return Denied;
    if(!display_server::valid(*state->displayRequest,value)){++state->displayRejected;return BadArgument;}
    *state->displayResponse=value;
    ++state->displayJobs;state->displayBlits+=value.count;
    displayComplete();suspend(TaskState::WaitingDisplay);
    return state->displayStopping?Interrupted:Ok;
}
uint32_t wmReceive(user::WmRequest& out) {
    using namespace user;
    if(state->table.current()!=state->wmSlot)return Denied;
    if(state->wmStopping)return Interrupted;
    if(!state->wmResponse || state->wmDone)suspend(TaskState::WaitingWm);
    if(state->wmStopping)return Interrupted;
    if(!state->wmRequest || state->wmDone || state->wmDelivered)return Busy;
    out=*state->wmRequest;state->wmDelivered=true;return Ok;
}
uint32_t wmReply(const user::WmResponse& value) {
    using namespace user;
    if(state->table.current()!=state->wmSlot || !state->wmRequest || !state->wmResponse || state->wmDone || !state->wmDelivered)return Denied;
    if(!wm::valid(*state->wmRequest,value)){++state->wmRejected;return BadArgument;}
    *state->wmResponse=value;
    if(value.kind==WmPlace)++state->wmPlaces;else if(value.kind==WmRoute)++state->wmRoutes;else ++state->wmGeometry;
    wmComplete();suspend(TaskState::WaitingWm);return state->wmStopping?Interrupted:Ok;
}
bool waitFileChange(uint32_t since,uint32_t mask,uint32_t deadline,bool forever) {
    const auto slot=state->table.current();
    if(slot==task::None || !state->contexts[slot].user || state->stopping)return false;
    auto& c=state->contexts[slot];
    c.watchSince=since;c.watchMask=mask;c.deadline=deadline;c.ipcForever=forever;
    // Retest immediately before suspension; changes are never consumed globally.
    if(!fileChangesSince(since,mask))suspend(TaskState::WaitingFiles);
    return !state->stopping;
}
bool waitIpc(uint32_t deadline,bool forever) {
    const auto slot=state->table.current();
    if (slot==task::None || !state->contexts[slot].user || state->stopping) return false;
    auto& c=state->contexts[slot];
    c.deadline=deadline;
    c.ipcForever=forever;
    suspend(TaskState::WaitingIpc);
    return !state->stopping;
}
bool waitApplication(uint32_t pid,uint32_t deadline,bool forever) {
    const auto slot=state->table.current();
    if (slot==task::None || !state->contexts[slot].user || state->stopping) return false;
    auto& c=state->contexts[slot];
    c.waitPid=pid; c.deadline=deadline; c.ipcForever=forever;
    suspend(TaskState::WaitingApp);
    c.waitPid=0;
    return !state->stopping;
}
void wakeIpc(uint32_t owner) {
    for (unsigned i=0;i<state->table.extent();++i) {
        const auto* t=state->table.at(i);
        if (t && t->id==owner && t->state==TaskState::WaitingIpc) {
            if (!state->table.wake(i)) panic();
            return;
        }
    }
}
uint32_t waitSync() {
    const auto slot=state->table.current();
    if (slot==task::None || !state->contexts[slot].user || state->stopping) panic();
    auto& c=state->contexts[slot];
    c.syncResult=user::Interrupted;
    suspend(TaskState::WaitingSync);
    return c.syncResult;
}
void wakeSync(unsigned i,uint32_t owner,uint32_t result) {
    const auto* t=state->table.at(i);
    if (!t||t->id!=owner||t->state!=TaskState::WaitingSync) panic();
    state->contexts[i].syncResult=result;
    if (!state->table.wake(i)) panic();
}
bool userFault(uint32_t vector,uint32_t error,uint32_t address) {
    const auto slot=state ? state->table.current() : task::None;
    if (slot==task::None || !state->contexts[slot].user) return false;
    auto& c=state->contexts[slot];
    c.faulted=true;
    if (!state->table.at(slot)->background) c.result=Action::Rejected;
    else c.exitCode=vector;
    flush(c);
    logNumber("USER FAULT id=",currentTask()); logNumber(" vector=",vector);
    logNumber(" error=",error); logNumber(" address=",address); serial("\r\n");
    suspend(TaskState::Exited);
    panic();
}
Code resumeEntry(module::Id program) {
    const auto slot=state->table.foreground();
    const auto* t=state->table.at(slot);
    if (!t || t->program!=program || t->state!=TaskState::WaitingChild || !state->table.wake(slot)) return nullptr;
    serial("MEM REUSE "); serial(module::filename(program)); serial("\r\n");
    state->contexts[slot].result=Action::Files;
    return state->contexts[slot].entry;
}
bool waitScheduledInput(int (*ready)()) {
    if (!state) return false;
    const auto slot=state->table.current();
    if (slot==task::None || (slot!=state->table.foreground() && !state->table.at(slot)->windowed)) return false;
    state->contexts[slot].ready=ready;
    suspend(TaskState::WaitingInput);
    state->contexts[slot].ready=nullptr;
    return true;
}
void stopBackgroundTasks(bool includePanel) {
    if (!state || state->table.foreground()!=task::None) return;
    if(includePanel){stopWm();stopDisplay();stopPanel();}
    smpSubsystemStopping(true);state->stopping=true;
    const auto deadline=hal::ticks()+100;
    while (state->table.size()>((state->panelSlot!=task::None?1u:0u)+(state->displaySlot!=task::None?1u:0u)+(state->wmSlot!=task::None?1u:0u))) {
        // Give cooperative clients time to shut down normally; an infinite
        // Ring 3 loop cannot prevent shutdown after the grace interval.
        if(task::due(hal::ticks(),deadline))for(unsigned i=0;i<state->table.extent();++i)
            if(endable(i))state->contexts[i].ending=true;
        const auto slot=dispatch();
        if (state->table.at(slot)->state==TaskState::Exited) reap(slot);
    }
    while(state->metadataStack&&!state->metadataWork.done)hal::idle();
    collectMetadata();
    state->stopping=false;smpSubsystemStopping(false);
}
bool tasksIdle() {
    if (!state) return true;
    logNumber("SCHED EXIT dispatches=",state->dispatches);
    logNumber(" idle=",state->idles);
    logNumber(" preemptions=",state->preemptions);
    logNumber(" deferred=",state->deferred); serial("\r\n");
    logNumber("DISK SCHED yields=",state->diskYields);logNumber(" sleeps=",state->diskSleeps);
    logNumber(" waiters=",state->storageWaits);logNumber(" queuedInput=",state->nativeDeferred);serial("\r\n");
    const char* names[]={"RPC PANEL calls=","RPC DISPLAY calls=","RPC WM calls="};
    for(unsigned i=0;i<3;++i){logNumber(names[i],state->rpcCount[i]);logNumber(" maxUs=",state->rpcMax[i]);serial("\r\n");}
    const auto live=state->table.size();
    logNumber("TASKS EXIT live=",live); serial("\r\n");
    logNumber("FS CONCURRENT peak=",state->storagePeak);logNumber(" remote=",state->storageRemote);logNumber(" fallback=",state->storageFallback);logNumber(" active=",state->storageGate.owners());serial("\r\n");
    logNumber("FS CACHE remote=",state->cacheRemote);logNumber(" active=",state->cacheActive);serial("\r\n");
    logNumber("WAL2 BACKGROUND completed=",state->metadataRuns);logNumber(" failed=",state->metadataErrors);
    logNumber(" active=",state->metadataStack?1u:0u);serial("\r\n");
    if (live || storageBusy() || !windowsIdle() || !ipcIdle() || !sharedIdle() || !syncIdle() || !applicationsIdle() || !librariesIdle()) return false;
    auto* old=state;
    state=nullptr;
    storageHooks(nullptr,nullptr);
    return release(old,Owner::Kernel);
}
}
