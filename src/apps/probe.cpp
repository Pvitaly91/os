#include "apps/library_demo.hpp"
#include "apps/memory_demo.hpp"
#include "apps/vmm_demo.hpp"
#include "core/smp.hpp"

// Diagnostic program, not a privileged helper. Each instance takes one
// of four deliberate fault paths; the scheduler must reap just this task.
extern "C" void app_main(unsigned fpMode) {
    using namespace os::user;
    (void)fpMode;
    os::library_demo::Args lib{};
    if(appArguments(&lib,sizeof lib)==sizeof lib){
        if(lib.magic==os::vmm_demo::Magic)os::vmm_demo::worker(lib.fault);
        if(lib.magic==os::library_demo::Magic)os::library_demo::probe(lib);
        if(lib.magic==os::memory_demo::Magic && lib.fault==os::memory_demo::Bytes){
            MemoryDetails d{};
            auto* data=memoryDetails(d) && d.largestPages<lib.fault/4096?
                static_cast<volatile uint8_t*>(allocate(lib.fault)):nullptr;
            if(data){
                data[0]=0x5a;data[lib.fault-1]=0xa5;
                log("MEM SCATTER FAULT ARMED\r\n");
                // Leave all heap extents allocated: Ring 3 must fault on the
                // live supervisor alias and the task reaper must recover them.
                (void)*reinterpret_cast<volatile uint32_t*>(os::memory_demo::Alias);
            }
            log("USER PROBE ERROR\r\n");invoke(Call::Exit);for(;;){}
        }
    }
    MemoryStats statsBuffer{};
    uint16_t selector;
    __asm {
        mov ax,cs
        mov selector,ax
    }
    if ((selector&3)!=3 || invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=Basic ||
        invoke(Call::FileMask)!=Denied || invoke(Call::InputEvent,0)!=Denied ||
        invoke(Call::TaskStart,15)!=Denied || invoke(Call::FileRemove,0)!=Denied ||
        invoke(Call::IpcOpen,0)!=Denied || invoke(Call::IpcSend,0)!=Denied ||
        invoke(Call::SharedCreate,4096)!=Denied || invoke(Call::SharedMap,0)!=Denied ||
        invoke(Call::SyncCreate,0)!=Denied || invoke(Call::SyncWait,0)!=Denied ||
        invoke(Call::AppLaunch,0)!=Denied || invoke(Call::AppWait,0)!=Denied ||
        invoke(Call::Stats,address(&statsBuffer))!=1 || !statsBuffer.totalKiB ||
        invoke(Call::Stats,0x10000)!=0 || invoke(Call::Stats,0xffffffffu)!=0 ||
        invoke(Call::Stats,0xc0000000u)!=0 || invoke(Call::Log,0x10000)!=0 ||
        invoke(static_cast<Call>(0xffffffffu))!=Invalid || invoke(Call::Release,0x100000)!=0) {
        log("USER PROBE ERROR\r\n"); invoke(Call::Exit); for (;;) {}
    }
    auto* data=static_cast<volatile uint32_t*>(allocate(4096));
    if (!data || *data!=0) { log("USER PROBE ERROR\r\n"); invoke(Call::Exit); for (;;) {} }
    *data=123;
    // Reject a buffer crossing into an unmapped page without partial writes.
    auto* tail=reinterpret_cast<volatile uint8_t*>(data)+4095;
    *tail='x';
    if (invoke(Call::Stats,address(const_cast<uint8_t*>(tail)))!=0 || *tail!='x' ||
        invoke(Call::Log,address(const_cast<uint8_t*>(tail)))!=0 ||
        invoke(Call::Release,address(const_cast<uint32_t*>(data))+1)!=0) {
        log("USER PROBE ERROR\r\n"); invoke(Call::Exit); for (;;) {}
    }
    if (!release(const_cast<uint32_t*>(data)) || release(const_cast<uint32_t*>(data))) {
        log("USER PROBE ERROR\r\n"); invoke(Call::Exit); for (;;) {}
    }
    log("USER PROBE ABI PASS\r\n");
    // On SMP, give the scheduler a chance to execute the deliberate fault
    // on an AP; the executing CPU is queried by a locally handled syscall.
    os::smp::Info topology{};
    (void)invoke(Call::SmpInfo,address(&topology));
    const auto awaitRemote=[&](){
        if(topology.online<2)return;
        const auto start=invoke(Call::Ticks);
        do{
            if(invoke(Call::CurrentCpu)!=topology.bspId){
                os::smp::Compute c{current(),10000,0,0};
                if(invoke(Call::Stats,address(&statsBuffer))==1&&statsBuffer.freeKiB<=statsBuffer.totalKiB&&
                    invoke(Call::SmpCompute,address(&c))==Ok&&c.result==os::smp::work(c.seed,c.rounds)&&
                    invoke(Call::CurrentCpu)!=topology.bspId)return;
            }
        }while(uint32_t(invoke(Call::Ticks)-start)<40);
    };
    switch (current()&3) {
    case 0:
        // Leave one owned page intentionally; fault teardown must reclaim it.
        if (!allocate(4096)) { log("USER PROBE ERROR\r\n"); invoke(Call::Exit); for (;;) {} }
        log("USER PROBE kernel read\r\n");
        awaitRemote();
        (void)*reinterpret_cast<volatile uint32_t*>(0x10000); break;
    case 1:
        log("USER PROBE read-only write\r\n");
        awaitRemote();
        *reinterpret_cast<volatile uint32_t*>(0xc0000000u)=0; break;
    case 2:
        log("USER PROBE CLI\r\n");
        awaitRemote();
        __asm cli
        break;
    case 3:
        log("USER PROBE port output\r\n");
        awaitRemote();
        __asm {
            mov dx,80h
            xor eax,eax
            out dx,al
        }
        break;
    }
    log("USER PROBE ERROR\r\n"); // must never reach here
    invoke(Call::Exit);
    for (;;) {}
}
