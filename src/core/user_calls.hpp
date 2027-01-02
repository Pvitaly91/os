#pragma once
#include <stdint.h>
#include "core/display.h"

namespace os::user {
// IA-32 INT 80h: EAX=call number, EBX=scalar or address of a fixed-width
// request, EAX=result. Other integer registers and user EFLAGS are preserved.
enum class Call : uint32_t {
#define OS_SYSCALL(name, number, capability) name=number,
#include "core/syscalls.def"
#undef OS_SYSCALL
};
constexpr uint32_t Abi=36, Invalid=0xffffffffu, BadAddress=0xfffffffeu,
                   Denied=0xfffffffdu, Unavailable=0xfffffffcu, BadArgument=0xfffffffbu,
                   Busy=0xfffffffau, NoPeer=0xfffffff9u, QueueFull=0xfffffff8u,
                   Empty=0xfffffff7u, Timeout=0xfffffff6u, Interrupted=0xfffffff5u,
                   NameInUse=0xfffffff4u, Abandoned=0xfffffff3u,
                   OutOfMemory=0xfffffff2u, WindowLimit=0xfffffff1u,
                   TaskLimit=0xfffffff0u, InvalidImage=0xffffffefu, Ok=0;
enum Capability : uint32_t { Basic=1, ReadFiles=2, WriteFiles=4, UI=8, Devices=16, Tasks=32, Ipc=64, Shared=128, Sync=256, Applications=512, Windows=1024, Documents=2048, SystemUI=4096, PanelService=8192, DisplayService=16384, WmService=32768, Surfaces=65536 };
// Generated from the same registry as the call enum: gaps are invalid.
constexpr uint32_t requiredCapability(Call call) {
    switch(call) {
#define OS_SYSCALL(name, number, capability) case Call::name: return capability;
#include "core/syscalls.def"
#undef OS_SYSCALL
    default: return 0;
    }
}
constexpr uint32_t ForegroundCaps=Basic|ReadFiles|WriteFiles|UI|Devices|Tasks|Ipc|Shared|Sync|Applications;
constexpr unsigned MaxLog=256, MaxText=512, MaxPath=1536, MaxName=766, MaxTransfer=65536, MaxEntries=16;
enum FileFlags : uint32_t { Directory=1, ReadOnly=2, Hidden=4, System=8, Archive=16 };
// Library entry and code are mapped in the caller only. Open is idempotent;
// the loader pins the image for the life of the process (no dangling unloads).
struct LibraryRequest { uint32_t module,abi,out; };
struct LibraryView { uint32_t module,abi,base,entry,bytes,readOnlyBytes,privateBytes,users; };
static_assert(sizeof(LibraryRequest)==12 && sizeof(LibraryView)==32,"library ABI");
// All addresses on the wire are uint32_t user VAs, not native pointers.
// File calls return os::Error (0=ok) or a high transport error above.
struct SpaceRequest { uint32_t drive,out; };
struct DiskInfo { uint64_t capacity,free; char type[16]; };
struct StatRequest { uint32_t path,out; };
struct FileInfo { uint64_t size; uint32_t flags; char name[MaxName]; uint16_t reserved; };
struct FileDetails { FileInfo info; uint32_t created,modified,accessed,accessTime; };
static_assert(sizeof(FileDetails)==800,"file details wire layout");
struct ListRequest { uint32_t path,first,entries,capacity,result; };
struct ListResult { uint32_t count,next; }; // next=Invalid at EOF
struct ReadRequest { uint32_t path,buffer,bytes,count,offsetLow,offsetHigh; };
struct WriteRequest { uint32_t path,buffer,bytes,primary; };
// Version output uses the fixed 40-byte os::FileVersion wire layout.
struct ReadVersionRequest { uint32_t path,buffer,bytes,count,version; };
struct SaveVersionRequest { uint32_t path,buffer,bytes,expected,next,primary; };
struct SameFileRequest { uint32_t first,second,out; };
// Coalesced drive-change notification. Read with timeout zero for an initial cursor.
constexpr uint32_t FileWatchForever=0xffffffffu, FileWatchDrives=0x03ffffffu;
struct FileWatchResult { uint32_t revision,changed; };
struct FileWatchRequest { uint32_t since,mask,timeout,out; };
struct ApplicationMetadataResult { char name[112];int32_t art; };
struct ApplicationMetadataRequest { uint32_t path,out; };
constexpr unsigned AppRegistryCapacity=8192;
struct AppRegistrySnapshot {uint32_t revision;char text[AppRegistryCapacity];};
struct AppDetails {char name[112];int32_t art;char version[24],author[40],extensions[96];uint32_t available;};
enum AppRegistryOperation:uint32_t {AppRegister=1,AppUnregister,AppCreateShortcut,AppSetDefaults,AppLaunchRegistered};
struct AppRegistryRequest {uint32_t operation,path,revision;};
struct TaskMetadataRequest { uint32_t pid,out; };
struct BindDocumentRequest { uint32_t path,readOnly; };
struct CopyRequest { uint32_t source,destination,replace,primary; };
// Service-only checked, same-volume no-overwrite rename or one-entry erase.
// Optional intent bits keep the same request layout and ordinary callers.
enum FileMutationFlags : uint32_t { MutationTrash=1u<<8, MutationRestore=1u<<9, MutationPurge=1u<<10 };
struct FileMutationRequest {uint32_t source,destination,flags,sizeLow,sizeHigh;};
// FILEOPS only: compare global filesystem revision and perform one write
// under the outer storage lock. The returned revision includes this write.
struct GuardedFileRequest {uint32_t operation,argument,expected,before,actual;};
struct FileTransferRequest {uint32_t source,destination,phase,move,replace,state;};
static_assert(sizeof(FileTransferRequest)==24,"file transfer wire layout");
struct FieldRequest { int32_t x,y,width; uint32_t attr,text; };
struct FillRequest { int32_t x,y,w,h; uint32_t rgb; };
struct TextRequest { int32_t x,y; uint32_t rgb,text; };
struct TaskListRequest { uint32_t records,capacity,count,totals; }; // optional TaskSummary output
struct TaskSummary {uint32_t ticks,busyTicks,totalKiB,freeKiB;};
struct TaskRecord {
    uint32_t id,parent,program,state,privilege,background,stackBytes,dispatches,preemptions,addressSpace;
    uint32_t cpuTicks,ramKiB,flags;
};
// Only the registered foreground system programs have SystemUI. No native
// Session, Display, driver callbacks or panel entry addresses cross the ABI.
constexpr unsigned SystemModeCount=20;
constexpr unsigned SettingsCatalogCapacity=3072;
struct SettingsCatalog { char text[SettingsCatalogCapacity]; };
constexpr unsigned AssociationCapacity=4096;
struct AssociationSnapshot { uint32_t revision; char text[AssociationCapacity]; };
constexpr unsigned AssociationTargetCapacity=256;
struct AssociationLookup { uint32_t name,out; };
struct AssociationSetRequest { uint32_t name,program; };
struct AssociationTarget { char path[AssociationTargetCapacity]; };
struct SettingsEmbedRequest { uint32_t path,index; };
struct SystemMode { uint32_t width,height,format; };
// UiProfile is a scalar. Never treat a syscall error as a valid bit mask.
struct UiIconRequest { uint32_t id,buffer,capacity,out; };
constexpr uint32_t UiBootEnhanced=1, UiNextEnhanced=2, UiRendering=4, UiFailed=8;
constexpr bool uiEnabled(uint32_t flags){return flags<16 && (flags&UiRendering)!=0;}
// ThemeState returns bit 0 = active theme, bit 1 = startup theme.
// ThemeSelect writes just one of those fields: bit 1 selects the startup field.
constexpr uint32_t ThemeAurora=1, ThemeStartup=2, ThemeMask=ThemeAurora|ThemeStartup;
// A failed query can also have bit 0 set. Keep the default theme on error.
constexpr uint32_t activeTheme(uint32_t state){return state<=ThemeMask ? state&ThemeAurora : 0u;}
struct SystemPreferences { uint32_t homeCursor,launchModule,accent,pointerSpeed,videoMode,startupGraphics; };
struct SystemSnapshot {
    SystemPreferences prefs;
    uint32_t caller,mouse,tone,link,count,graphics;
    SystemMode mode,modes[SystemModeCount];
    char notice[128];
    uint32_t prefsSaveFailed;
};
struct SystemPanelRequest { uint32_t selected; int32_t x,y; };
static_assert(sizeof(SystemPreferences)==24 && sizeof(SystemSnapshot)==432 &&
              sizeof(SystemPanelRequest)==12,"system UI wire ABI");
// Single kernel-mediated RPC. No user or kernel pointers, and no framebuffer
// mapping. Reply commands are validated together before any pixels are drawn.
constexpr unsigned PanelCommands=32, PanelTextBytes=32, PanelSlots=WINDOW_CAPACITY, PanelTitleBytes=32;
constexpr uint32_t PanelManaged=0x100;
constexpr int PanelFallback=-2;
enum PanelDrawKind : uint32_t { PanelFill=1, PanelText=2 };
struct PanelEntry { uint32_t program; char title[PanelTitleBytes]; };
struct PanelRequest {
    uint32_t token,width,height,format,clock,accent,program;
    int32_t x,y;
    uint32_t slots,focus;
    PanelEntry entries[PanelSlots];
};
struct PanelDraw { uint32_t kind,rgb; int32_t x,y,w,h; char text[PanelTextBytes]; };
struct PanelResponse { uint32_t token,count; int32_t result; PanelDraw commands[PanelCommands]; uint32_t surfaceToken; };
static_assert(sizeof(PanelRequest)==44+PanelSlots*sizeof(PanelEntry) && sizeof(PanelDraw)==56 && sizeof(PanelResponse)==1808,"panel IPC ABI");
// Display server receives only immutable geometry and frame-local layer IDs.
// Retained windows, background and a bounded disjoint rectangle plan.
constexpr unsigned DisplayLayers=WINDOW_CAPACITY, DisplayBlits=81;
struct DisplayRect { int32_t x,y,w,h; };
struct DisplayLayer { uint32_t plane; DisplayRect frame,source; };
struct DisplayRequest {
    uint32_t token,width,height,count;
    DisplayRect dirty;
    DisplayLayer layers[DisplayLayers]; // back to front, visible + painted only
};
struct DisplayBlit { uint32_t plane; int32_t sx,sy,x,y,w,h; };
struct DisplayResponse { uint32_t token,count; DisplayBlit commands[DisplayBlits]; };
static_assert(sizeof(DisplayRequest)==32+DisplayLayers*36 && sizeof(DisplayResponse)==2276,"display IPC ABI");
// Window policy RPC: immutable screen/window snapshots; no PIDs, pixel data,
// handles, user/kernel addresses or driver calls. Slot IDs are scene-local.
constexpr unsigned WmSlots=WINDOW_CAPACITY, WmNone=WmSlots;
enum WmKind : uint32_t { WmPlace=1,WmRoute,WmGeometry };
enum WmFlags : uint32_t { WmMinimized=1,WmCaptured=2 };
struct WmRow { uint32_t slot,flags; DisplayRect frame; };
struct WmState {
    DisplayRect frame,normal,initial;
    int32_t grabX,grabY;
    uint32_t capture,maximized;
};
struct WmRequest {
    uint32_t token,kind,width,height,barY,count,slot,key;
    int32_t x,y;
    uint32_t buttons,pressed,minW,minH,managed;
    WmState state;
    WmRow rows[WmSlots]; // back to front
};
struct WmResponse {
    uint32_t token,kind,deliver,activate,minimize,forward,op,cursor;
    WmState state;
};
static_assert(sizeof(WmState)==64 && sizeof(WmRequest)==124+WmSlots*24 && sizeof(WmResponse)==96,"window manager IPC ABI");
// A named/anonymous endpoint belongs to exactly one live task. IDs are task
// IDs (never pointers); send never blocks and receive optionally blocks.
constexpr unsigned IpcNameBytes=32, IpcPayload=96, IpcDepth=4;
constexpr uint32_t IpcForever=0xffffffffu;
struct IpcSendRequest { uint32_t destination,type,token,bytes,buffer; };
struct IpcReceiveRequest { uint32_t out,timeout; };
struct IpcCallRequest { uint32_t destination,type,token,bytes,buffer,replyType,out,timeout; };
struct IpcMessage { uint32_t sender,type,token,bytes; uint8_t data[IpcPayload]; };
// One guarded virtual slot per object, only mapped into permitted tasks.
constexpr uint32_t SharedSlots=40, SharedStride=8*1024*1024, SharedMaxBytes=SharedStride-4096;
constexpr uint32_t SharedRead=1, SharedWrite=2, SharedReadWrite=SharedRead|SharedWrite;
struct SharedGrantRequest { uint32_t handle,task,rights; }; // 0 = revoke if unmapped
struct SharedMapRequest { uint32_t handle,rights,out; };
struct SharedInfoRequest { uint32_t handle,out; };
struct SharedView { uint32_t address,bytes,mappedBytes,rights; };
struct SharedRecord { uint32_t owner,bytes,mappedBytes,granted,mapped,address; };
// All durations use 100 Hz PIT ticks. Abandoned acquires the mutex, but
// the caller must repair any protected state before releasing it.
enum SyncKind : uint32_t { Mutex=1, Semaphore=2, AutoEvent=3, ManualEvent=4 };
constexpr uint32_t SyncSlots=16, SyncForever=0xffffffffu, SyncMaxCount=0x7fffffffu;
constexpr uint32_t SyncWaitRight=1, SyncSignalRight=2, SyncAll=3;
struct SyncCreateRequest { uint32_t kind,initial,maximum; };
struct SyncGrantRequest { uint32_t handle,task,rights; };
struct SyncWaitRequest { uint32_t handle,timeout; };
struct SyncSignalRequest { uint32_t handle,count; };
struct SyncInfoRequest { uint32_t handle,out; };
struct SyncRecord { uint32_t kind,creator,value,maximum,holder,waiters,rights,abandoned; };
// One client surface per window. Coordinates are relative to the client area.
constexpr uint32_t WindowTitleBytes=128, WindowForever=0xffffffffu;
enum WindowKind : uint32_t { WinKey=1, WinPointer, WinResize, WinClose, WinFocus, WinMove, WinInputReset, WinDismissPopup, WinDrop };
struct WindowInfo { uint32_t handle,width,height,focused; };
struct WindowCreateRequest { uint32_t title,width,height,out; };
struct WindowPresentRequest { uint32_t handle,shared,width,height; };
struct WindowEventRequest { uint32_t handle,out,timeout; };
struct WindowInfoRequest { uint32_t handle,out; };
struct WindowEvent {
    uint32_t kind,key,buttons,pressed;
    int32_t x,y;
    WindowInfo info;
};
static_assert(sizeof(WindowEvent)==40 && sizeof(WindowInfo)==16 && sizeof(WindowCreateRequest)==16 &&
    sizeof(WindowPresentRequest)==16 && sizeof(WindowEventRequest)==12 && sizeof(WindowInfoRequest)==8,"window ABI");
// One private shared-memory lease per owned window. Zero window selects the
// caller's document window; independent clients supply their own handle.
// Token changes on replacement; stride is in pixels, damage is client-local.
constexpr unsigned SurfaceFontBytes=GUI_FONT_ATLAS_BYTES;
// Reserved selectors, accepted only by the matching system component.
constexpr uint32_t SurfaceDesktop=0xffff0001u, SurfacePanel=0xffff0002u;
struct SurfaceAcquireRequest { uint32_t window,out; };
struct SurfaceView { uint32_t token,address,bytes,width,height,stride; };
struct SurfaceSubmitRequest { uint32_t window,token,width,height,x,y,w,h; };
struct SurfaceReleaseRequest { uint32_t window,token; };
static_assert(sizeof(SurfaceAcquireRequest)==8 && sizeof(SurfaceView)==24 && sizeof(SurfaceSubmitRequest)==32 && sizeof(SurfaceReleaseRequest)==8,"surface ABI");
// Pointer-free snapshot; user cannot modify preferences, display mode or caller.
struct DesktopSelection {
    uint32_t revision,top,mask,all,command;
};
struct DocumentState {
    char directory[MaxPath],selected[MaxPath],clipboard[MaxPath],notice[128];
    uint32_t cursor,caller,width,height,format,accent,pointerSpeed,videoMode,viewOnly,graphics,mouse;
    DesktopSelection desktop;
};
struct DocumentGeometry {
    int32_t x,y,w,h,sourceX,sourceY,sourceW,sourceH;
    uint32_t cached,managed,capture,maximized;
};
enum DocumentDrawKind : uint32_t { DocFill=1, DocText };
struct DocumentDraw { uint32_t kind; int32_t x,y,w,h; uint32_t rgb,text; };
// DocOverlay begins an incremental update of the owned window. DocPresent commits it.
// DocExecute launches an installed public module by ID. Files resolves the path; the loader validates the image.
// Launch data is an opaque, copied byte sequence, not a pointer to the parent.
// A joinable exit record is retained until AppWait/AppDetach or launcher exit.
constexpr uint32_t AppMaxArguments=1536, AppSlots=64, AppDetached=1, AppForever=0xffffffffu;
enum AppState : uint32_t { AppLive=1, AppExited=2 };
enum AppExitKind : uint32_t { AppNormal=0, AppFault=1, AppTerminated=2 };
struct AppLaunchRequest { uint32_t program,flags,arguments,bytes; };
// Absolute executable path and optional absolute document path (or null).
struct AppPathRequest { uint32_t program,document; };
struct AppInfoRequest { uint32_t pid,out; }; // pid=0 means self
struct AppArgumentsRequest { uint32_t buffer,capacity; };
struct AppWaitRequest { uint32_t pid,timeout,out; };
struct AppRecord { uint32_t pid,launcher,program,flags,state,argumentBytes,exitCode,exitKind; };
static_assert(sizeof(AppLaunchRequest)==16 && sizeof(AppInfoRequest)==8 && sizeof(AppArgumentsRequest)==8 &&
              sizeof(AppWaitRequest)==12 && sizeof(AppRecord)==32,"fixed application wire layout");
static_assert(sizeof(SyncCreateRequest)==12 && sizeof(SyncGrantRequest)==12 &&
              sizeof(SyncWaitRequest)==8 && sizeof(SyncSignalRequest)==8 &&
              sizeof(SyncInfoRequest)==8 && sizeof(SyncRecord)==32,"fixed synchronization wire layout");
static_assert(sizeof(SharedGrantRequest)==12 && sizeof(SharedMapRequest)==12 &&
              sizeof(SharedInfoRequest)==8 && sizeof(SharedView)==16 &&
              sizeof(SharedRecord)==24,"fixed shared-memory wire layout");
static_assert(sizeof(IpcSendRequest)==20 && sizeof(IpcReceiveRequest)==8 &&
              sizeof(IpcCallRequest)==32 && sizeof(IpcMessage)==112,"fixed IPC wire layout");
static_assert(sizeof(StatRequest)==8 && sizeof(SpaceRequest)==8 && sizeof(ListResult)==8 &&
    sizeof(WriteRequest)==16 && sizeof(CopyRequest)==16 && sizeof(FieldRequest)==20 &&
    sizeof(FillRequest)==20 && sizeof(TextRequest)==16 && sizeof(TaskListRequest)==16 && sizeof(TaskSummary)==16 &&
    sizeof(DocumentState)==4800 && sizeof(DocumentGeometry)==48 && sizeof(DocumentDraw)==28,
    "fixed remaining syscall records");
static_assert(sizeof(DiskInfo)==32 && sizeof(FileInfo)==784 && sizeof(ListRequest)==20 &&
              sizeof(ReadRequest)==24 && sizeof(TaskRecord)==52,"fixed syscall wire layout");
}
