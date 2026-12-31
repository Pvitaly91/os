#include "apps/user_api.hpp"
#include "core/system_api.hpp"
#include "core/api_error.hpp"
namespace {
namespace u=os::user;
namespace s=os::system;
using namespace u;
using s::Status;
using s::Value;
using s::valueResult;
using s::flagResult;
Status information(s::Info* out) {
    if(!out)return BadAddress;
    const auto abi=invoke(Call::Version);
    if(abi<s::MinKernelAbi||s::statusWord(abi))return Unavailable;
    const auto caps=invoke(Call::Capabilities);
    if(s::statusWord(caps))return caps;
    *out={s::ApiVersion,sizeof(s::Info),abi,s::Features,caps,sizeof(void*)};
    return Ok;
}
s::Allocation alloc(uint32_t bytes) {
    if(!bytes)return {BadArgument,nullptr};
    const auto raw=invoke(Call::Allocate,bytes);
    if(s::statusWord(raw))return {raw,nullptr};
    return raw?s::Allocation{Ok,reinterpret_cast<void*>(raw)}:s::Allocation{OutOfMemory,nullptr};
}
Status freeMemory(void* p){return p?flagResult(invoke(Call::Release,address(p)),BadArgument):BadArgument;}
Status memoryStats(MemoryStats* out){return out?flagResult(invoke(Call::Stats,address(out)),BadAddress):BadAddress;}
Status memoryDetail(MemoryDetails* out){return out?invoke(Call::MemoryDetails,address(out)):BadAddress;}
Value currentProcess(){return valueResult(invoke(Call::Current),NoPeer);}
Value currentCpu(){return valueResult(invoke(Call::CurrentCpu));}
Status suspend(uint32_t n){return flagResult(invoke(Call::Sleep,n),Interrupted);}
Status yieldExecution(){return suspend(0);}
Value stopping(){return valueResult(invoke(Call::StopRequested));}
Status writeLog(const char* text){return text?flagResult(invoke(Call::Log,address(text)),BadAddress):BadAddress;}
Value launch(uint32_t program,const void* args,uint32_t bytes,uint32_t flags){
    return valueResult(u::appLaunch(static_cast<os::module::Id>(program),args,bytes,flags),Unavailable);
}
Status processInfo(uint32_t id,AppRecord* out){
    const AppInfoRequest r{id,address(out)};
    return out?invoke(Call::AppInfo,address(&r)):BadAddress;
}
Value arguments(void* out,uint32_t capacity){return valueResult(u::appArguments(out,capacity));}
Status waitProcess(uint32_t id,AppRecord* out,uint32_t timeout){
    const AppWaitRequest r{id,timeout,address(out)};
    return out?invoke(Call::AppWait,address(&r)):BadAddress;
}
Status listProcesses(TaskRecord* rows,uint32_t capacity,uint32_t* count,TaskSummary* totals){
    const TaskListRequest r{address(rows),capacity,address(count),address(totals)};
    return rows&&count?invoke(Call::TaskList,address(&r)):BadAddress;
}
Status terminateProcess(uint32_t id){return invoke(Call::TaskTerminate,id);}
Value findPeer(const char* name){return name?valueResult(u::ipcFind(name),NoPeer):Value{BadAddress,0};}
Status receive(IpcMessage* out,uint32_t timeout){
    const IpcReceiveRequest r{address(out),timeout};
    return out?invoke(Call::IpcReceive,address(&r)):BadAddress;
}
Status rpc(uint32_t peer,uint32_t type,uint32_t token,const void* data,uint32_t bytes,uint32_t replyType,IpcMessage* out,uint32_t timeout){
    const IpcCallRequest r{peer,type,token,bytes,address(data),replyType,address(out),timeout};
    return out?invoke(Call::IpcCall,address(&r)):BadAddress;
}
Value sharedCreate(uint32_t bytes){return valueResult(u::sharedCreate(bytes),Unavailable);}
Status mapShared(uint32_t h,uint32_t rights,SharedView* out){
    const SharedMapRequest r{h,rights,address(out)};
    return out?invoke(Call::SharedMap,address(&r)):BadAddress;
}
Status sharedInformation(uint32_t h,SharedRecord* out){
    const SharedInfoRequest r{h,address(out)};
    return out?invoke(Call::SharedInfo,address(&r)):BadAddress;
}
Value syncCreate(uint32_t kind,uint32_t initial,uint32_t maximum){return valueResult(u::syncCreate(kind,initial,maximum),Unavailable);}
Status syncInformation(uint32_t h,SyncRecord* out){
    const SyncInfoRequest r{h,address(out)};
    return out?invoke(Call::SyncInfo,address(&r)):BadAddress;
}
Status cpuInformation(os::smp::Info* out){return out?invoke(Call::SmpInfo,address(out)):BadAddress;}
Status cpuStats(os::smp::CpuStats* out){return out?invoke(Call::SmpCpuStats,address(out)):BadAddress;}
}
extern "C" uint32_t system_main(uint32_t version,uint32_t capacity,os::system::Api* out){
    using namespace os::system;
    if(!out)return BadAddress;
    if(!compatible(version,capacity))return BadArgument;
    os::system::Info info{};
    const auto status=information(&info);if(status!=Ok)return status;
    // No mutable process-global state and no additional capability.
    const Api api{ApiVersion,sizeof(Api),information,os::user::apiError,alloc,freeMemory,memoryStats,memoryDetail,
        currentProcess,currentCpu,os::user::ticks,suspend,yieldExecution,stopping,writeLog,os::user::exit,
        launch,processInfo,arguments,waitProcess,os::user::appDetach,listProcesses,terminateProcess,
        os::user::ipcOpen,findPeer,os::user::ipcSend,receive,rpc,os::user::ipcReply,os::user::ipcClose,
        ::sharedCreate,os::user::sharedGrant,mapShared,os::user::sharedUnmap,os::user::sharedClose,sharedInformation,
        ::syncCreate,os::user::syncGrant,os::user::syncWait,os::user::syncSignal,os::user::syncReset,os::user::syncClose,syncInformation,
        cpuInformation,cpuStats};
    *out=api;return Ok;
}
