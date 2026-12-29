#pragma once
#include "core/task_api.hpp"
#include "core/user_calls.hpp"
#include "core/gdi_api.h"
namespace os::user {
inline uint32_t invoke(Call operation,uint32_t arg=0) {
    uint32_t result;
    __asm {
        mov eax,operation
        mov ebx,arg
        int 80h
        mov result,eax
    }
    return result;
}
inline uint32_t address(const void* p) { return reinterpret_cast<uint32_t>(p); }
inline uint32_t fileWatch(uint32_t since,uint32_t mask,FileWatchResult& result,uint32_t timeout=FileWatchForever){
    const FileWatchRequest r{since,mask,timeout,address(&result)};
    return invoke(Call::FileWatch,address(&r));
}
inline uint32_t current() { return invoke(Call::Current); }
inline void* allocate(uint32_t bytes) { return reinterpret_cast<void*>(invoke(Call::Allocate,bytes)); }
inline int release(void* p) { return invoke(Call::Release,address(p)); }
inline void stats(MemoryStats* p) { invoke(Call::Stats,address(p)); }
inline bool memoryDetails(MemoryDetails& d) {return invoke(Call::MemoryDetails,address(&d))==Ok;}
inline bool sleep(uint32_t ticks) { return invoke(Call::Sleep,ticks)!=0; }
inline bool yield() { return sleep(0); }
inline void log(const char* s) { invoke(Call::Log,address(s)); }
inline uint32_t ticks() { return invoke(Call::Ticks); }
inline bool stopRequested() { return invoke(Call::StopRequested)!=0; }
inline uint32_t ipcOpen(const char* name=nullptr) { return invoke(Call::IpcOpen,address(name)); }
inline uint32_t ipcFind(const char* name) { return invoke(Call::IpcFind,address(name)); }
inline uint32_t ipcSend(uint32_t destination,uint32_t type,uint32_t token,const void* data=nullptr,uint32_t bytes=0) {
    const IpcSendRequest r{destination,type,token,bytes,address(data)};
    return invoke(Call::IpcSend,address(&r));
}
inline uint32_t ipcReceive(IpcMessage& out,uint32_t timeout=IpcForever) {
    const IpcReceiveRequest r{address(&out),timeout};
    return invoke(Call::IpcReceive,address(&r));
}
inline uint32_t ipcClose() { return invoke(Call::IpcClose); }
inline uint32_t ipcCall(uint32_t destination,uint32_t type,uint32_t token,const void* data,uint32_t bytes,
                        uint32_t replyType,IpcMessage& out,uint32_t timeout) {
    const IpcCallRequest r{destination,type,token,bytes,address(data),replyType,address(&out),timeout};
    return invoke(Call::IpcCall,address(&r));
}
inline uint32_t ipcReply(uint32_t destination,uint32_t type,uint32_t token,const void* data,uint32_t bytes) {
    const IpcSendRequest r{destination,type,token,bytes,address(data)};
    return invoke(Call::IpcReply,address(&r));
}
inline uint32_t sharedCreate(uint32_t bytes) { return invoke(Call::SharedCreate,bytes); }
inline uint32_t sharedGrant(uint32_t handle,uint32_t task,uint32_t rights) {
    const SharedGrantRequest r{handle,task,rights};
    return invoke(Call::SharedGrant,address(&r));
}
inline uint32_t sharedMap(uint32_t handle,uint32_t rights,SharedView& out) {
    const SharedMapRequest r{handle,rights,address(&out)};
    return invoke(Call::SharedMap,address(&r));
}
inline uint32_t sharedUnmap(uint32_t handle) { return invoke(Call::SharedUnmap,handle); }
inline uint32_t sharedClose(uint32_t handle) { return invoke(Call::SharedClose,handle); }
inline uint32_t sharedInfo(uint32_t handle,SharedRecord& out) {
    const SharedInfoRequest r{handle,address(&out)};
    return invoke(Call::SharedInfo,address(&r));
}
inline uint32_t syncCreate(uint32_t kind,uint32_t initial=0,uint32_t maximum=1) {
    const SyncCreateRequest r{kind,initial,maximum};
    return invoke(Call::SyncCreate,address(&r));
}
inline uint32_t syncGrant(uint32_t h,uint32_t task,uint32_t rights) {
    const SyncGrantRequest r{h,task,rights};
    return invoke(Call::SyncGrant,address(&r));
}
inline uint32_t syncWait(uint32_t h,uint32_t timeout=SyncForever) {
    const SyncWaitRequest r{h,timeout};
    return invoke(Call::SyncWait,address(&r));
}
inline uint32_t syncSignal(uint32_t h,uint32_t count=1) {
    const SyncSignalRequest r{h,count};
    return invoke(Call::SyncSignal,address(&r));
}
inline uint32_t syncReset(uint32_t h) { return invoke(Call::SyncReset,h); }
inline uint32_t syncClose(uint32_t h) { return invoke(Call::SyncClose,h); }
inline uint32_t syncInfo(uint32_t h,SyncRecord& out) {
    const SyncInfoRequest r{h,address(&out)};
    return invoke(Call::SyncInfo,address(&r));
}
inline uint32_t windowCreate(const char* title,uint32_t w,uint32_t h,WindowInfo& out) {
    const WindowCreateRequest r{address(title),w,h,address(&out)};
    return invoke(Call::WindowCreate,address(&r));
}
inline uint32_t windowPresent(const WindowInfo& info,uint32_t shared) {
    const WindowPresentRequest r{info.handle,shared,info.width,info.height};
    return invoke(Call::WindowPresent,address(&r));
}
inline uint32_t windowEvent(uint32_t handle,WindowEvent& out,uint32_t timeout=WindowForever) {
    const WindowEventRequest r{handle,address(&out),timeout};
    return invoke(Call::WindowEvent,address(&r));
}
inline uint32_t windowInfo(uint32_t handle,WindowInfo& out) {
    const WindowInfoRequest r{handle,address(&out)};
    return invoke(Call::WindowInfo,address(&r));
}
inline uint32_t windowClose(uint32_t handle) {return invoke(Call::WindowClose,handle);}
inline uint32_t surfaceAcquire(uint32_t window,SurfaceView& out) {
    const SurfaceAcquireRequest r{window,address(&out)};
    return invoke(Call::SurfaceAcquire,address(&r));
}
inline uint32_t surfaceSubmit(uint32_t window,const SurfaceView& s,GdiRect dirty) {
    const SurfaceSubmitRequest r{window,s.token,s.width,s.height,uint32_t(dirty.x),uint32_t(dirty.y),uint32_t(dirty.w),uint32_t(dirty.h)};
    return invoke(Call::SurfaceSubmit,address(&r));
}
inline uint32_t surfaceRelease(uint32_t window,uint32_t token) {
    const SurfaceReleaseRequest r{window,token};
    return invoke(Call::SurfaceRelease,address(&r));
}
inline uint32_t appLaunch(module::Id program,const void* args=nullptr,uint32_t bytes=0,uint32_t flags=0) {
    const AppLaunchRequest r{uint32_t(program),flags,address(args),bytes};
    return invoke(Call::AppLaunch,address(&r));
}
inline uint32_t appInfo(uint32_t pid,AppRecord& out) {
    const AppInfoRequest r{pid,address(&out)};
    return invoke(Call::AppInfo,address(&r));
}
inline uint32_t appArguments(void* data,uint32_t capacity) {
    const AppArgumentsRequest r{address(data),capacity};
    return invoke(Call::AppArguments,address(&r));
}
inline uint32_t appWait(uint32_t pid,AppRecord& out,uint32_t timeout=AppForever) {
    const AppWaitRequest r{pid,timeout,address(&out)};
    return invoke(Call::AppWait,address(&r));
}
inline uint32_t appDetach(uint32_t pid) { return invoke(Call::AppDetach,pid); }
inline void exit(uint32_t code=0) { invoke(Call::Exit,code); for (;;) {} }
inline void run(unsigned fpMode,app::BackgroundMain body) {
    const OsMemory memory{allocate,release,stats};
    const app::BackgroundApi api{current,&memory,yield,sleep,log,ticks,stopRequested,fpMode};
    body(&api);
    invoke(Call::Exit);
    // A successful Exit never returns. Do not fall through to a kernel address.
    for (;;) {}
}
}
