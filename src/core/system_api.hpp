#pragma once
#include "core/user_calls.hpp"
#include "core/memory_api.h"
#include "core/smp.hpp"

// Native process-local ABI. No kernel pointer or instruction-level syscall
// contract is required by consumers. New versions must preserve v1 exactly.
namespace os::system {
using Status=uint32_t;
using namespace os::user;
constexpr uint32_t ApiVersion=0x00010000u, MinKernelAbi=36;
enum Feature:uint32_t { Processes=1, CurrentExecution=2, Memory=4, Messaging=8,
    SharedMemory=16, Synchronization=32, CpuInformation=64, Threads=128 };
constexpr uint32_t Features=Processes|CurrentExecution|Memory|Messaging|SharedMemory|Synchronization|CpuInformation;
struct Value {Status status;uint32_t value;};
struct Allocation {Status status;void* data;};
struct Info {uint32_t version,bytes,kernelAbi,features,capabilities,pointerBytes;};
// Raw status codes are reserved at the top of the word, unlike user virtual
// addresses (which can have bit 31 set). Handle/PID values are below bit 31.
constexpr bool statusWord(uint32_t value){return value>=InvalidImage;}
constexpr Value valueResult(uint32_t raw,Status zeroStatus=Ok){
    return statusWord(raw)?Value{raw,0}:raw?Value{Ok,raw}:Value{zeroStatus,0};
}
constexpr Status flagResult(uint32_t raw,Status falseStatus){
    return raw==1?Ok:raw==0?falseStatus:statusWord(raw)?raw:Invalid;
}
struct Api {
    uint32_t version,bytes;
    Status (*info)(Info*);
    const char* (*errorText)(Status);
    Allocation (*allocate)(uint32_t);
    Status (*release)(void*);
    Status (*memoryStats)(MemoryStats*);
    Status (*memoryDetails)(MemoryDetails*);
    Value (*currentProcess)();
    Value (*currentCpu)();
    uint32_t (*ticks)(); // unsigned wrapping counter, never encoded as a status
    Status (*sleep)(uint32_t);
    Status (*yield)();
    Value (*stopRequested)();
    Status (*log)(const char*);
    void (*exitProcess)(uint32_t);
    Value (*launch)(uint32_t,const void*,uint32_t,uint32_t);
    Status (*processInfo)(uint32_t,AppRecord*);
    Value (*arguments)(void*,uint32_t);
    Status (*waitProcess)(uint32_t,AppRecord*,uint32_t);
    Status (*detachProcess)(uint32_t);
    Status (*listProcesses)(TaskRecord*,uint32_t,uint32_t*,TaskSummary*);
    Status (*terminateProcess)(uint32_t);
    Status (*ipcOpen)(const char*);
    Value (*ipcFind)(const char*);
    Status (*ipcSend)(uint32_t,uint32_t,uint32_t,const void*,uint32_t);
    Status (*ipcReceive)(IpcMessage*,uint32_t);
    Status (*ipcCall)(uint32_t,uint32_t,uint32_t,const void*,uint32_t,uint32_t,IpcMessage*,uint32_t);
    Status (*ipcReply)(uint32_t,uint32_t,uint32_t,const void*,uint32_t);
    Status (*ipcClose)();
    Value (*sharedCreate)(uint32_t);
    Status (*sharedGrant)(uint32_t,uint32_t,uint32_t);
    Status (*sharedMap)(uint32_t,uint32_t,SharedView*);
    Status (*sharedUnmap)(uint32_t);
    Status (*sharedClose)(uint32_t);
    Status (*sharedInfo)(uint32_t,SharedRecord*);
    Value (*syncCreate)(uint32_t,uint32_t,uint32_t);
    Status (*syncGrant)(uint32_t,uint32_t,uint32_t);
    Status (*syncWait)(uint32_t,uint32_t);
    Status (*syncSignal)(uint32_t,uint32_t);
    Status (*syncReset)(uint32_t);
    Status (*syncClose)(uint32_t);
    Status (*syncInfo)(uint32_t,SyncRecord*);
    Status (*cpuInfo)(smp::Info*);
    Status (*cpuStats)(smp::CpuStats*);
    // Thread capability is deliberately absent until the kernel implements it.
};
using Start=Status(*)(uint32_t version,uint32_t capacity,Api* out);
constexpr bool compatible(uint32_t version,uint32_t capacity){
    return version==ApiVersion&&capacity>=sizeof(Api);
}
inline bool valid(const Api& a){
    return a.version==ApiVersion && a.bytes==sizeof(Api) &&
        a.info&&a.errorText&&a.allocate&&a.release&&a.memoryStats&&a.memoryDetails&&
        a.currentProcess&&a.currentCpu&&a.ticks&&a.sleep&&a.yield&&a.stopRequested&&a.log&&a.exitProcess&&
        a.launch&&a.processInfo&&a.arguments&&a.waitProcess&&a.detachProcess&&a.listProcesses&&a.terminateProcess&&
        a.ipcOpen&&a.ipcFind&&a.ipcSend&&a.ipcReceive&&a.ipcCall&&a.ipcReply&&a.ipcClose&&
        a.sharedCreate&&a.sharedGrant&&a.sharedMap&&a.sharedUnmap&&a.sharedClose&&a.sharedInfo&&
        a.syncCreate&&a.syncGrant&&a.syncWait&&a.syncSignal&&a.syncReset&&a.syncClose&&a.syncInfo&&a.cpuInfo&&a.cpuStats;
}
static_assert(sizeof(Value)==8 && sizeof(Info)==24,"system API records");
#if defined(_M_IX86)
static_assert(sizeof(Api)==8+43*4,"system library ABI v1");
#endif
}
