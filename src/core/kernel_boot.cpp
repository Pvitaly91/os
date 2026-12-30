#include "core/hal.hpp"

namespace os::hal {
bool runKernel(const Machine& machine,void* ctx){
    if(!bind(machine))return false;
    const auto& b=machine.boot;
    auto log=machine.session->log;
    if(!b.prepareInterrupts(ctx))return false;
    if(!b.prepareMemory(ctx)){b.stopInterrupts(ctx);return false;}
    machine.power.discover();
    if(!b.startVirtualMemory(ctx)){b.stopInterrupts(ctx);return false;}
    if(!b.startClock(ctx)){
        b.stopInterrupts(ctx);b.stopVirtualMemory(ctx);return false;
    }
    if(!b.startTimer(ctx)){
        b.stopInterrupts(ctx);b.stopVirtualMemory(ctx);return false;
    }
    if(!b.startDiagnostics(ctx)){
        b.stopInterrupts(ctx);b.stopVirtualMemory(ctx);return false;
    }
    if(!b.startTasks(ctx)){
        b.stopDiagnostics(ctx);b.stopInterrupts(ctx);b.stopVirtualMemory(ctx);return false;
    }
    b.discoverDevices(ctx);
    log("HAL READY ");log(machine.description.name);log("\r\n");
    const DriveMount* mounts=nullptr;size_t count=0;
    b.bootMounts(ctx,mounts,count);
    const int rc=runSession(*machine.session,mounts,count);
    b.stopBackgroundTasks(ctx);
    stopDriverHardware();
    const bool devices=b.releaseDevices(ctx);
    b.stopInterrupts(ctx);
    b.stopDiagnostics(ctx);
    const bool tasks=b.finishTasks(ctx);
    const bool modules=devices&&b.releaseModules(ctx);
    const bool vm=b.stopVirtualMemory(ctx);
    const bool memory=b.memoryIdle(ctx);
    log(memory&&tasks&&modules&&vm?"HAL EXIT clean\r\n":"HAL EXIT error\r\n");
    return rc&&memory&&tasks&&modules&&vm;
}
}
