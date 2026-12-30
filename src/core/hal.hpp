#pragma once
#include "core/session.hpp"
#include "core/memory.hpp"
#include "core/power.hpp"
#include "core/hal_clock.h"

namespace os::hal {
constexpr uint32_t Abi=1;
constexpr uint32_t SchedulerHz=100;
enum class Architecture:uint32_t { X86=1, X86_64, Arm32, Arm64 };
enum class Firmware:uint32_t { Bios=1,Uefi,DeviceTree,Other };
enum Feature:uint32_t { UserIsolation=1,VirtualMemory=2,Preemption=4,PortIo=8 };
struct Description {
    Architecture architecture;
    Firmware firmware;
    uint32_t addressBits,pageBytes,features;
    const char* name;
};
struct InterruptOps {
    // The opaque token restores the preceding local IRQ mask, including in
    // nested critical sections. It is not a lock for multiple processors.
    uint32_t (*save)();
    void (*restore)(uint32_t);
    void (*idle)(); // atomically enable/wait on the executing CPU
    uint32_t (*schedulerTicks)(); // SchedulerHz, modulo 2^32
};
struct MemoryOps {
    void* (*allocate)(uint32_t bytes,memory::Owner);
    bool (*release)(void*,memory::Owner);
    bool (*userRange)(uint64_t address,uint32_t bytes,bool write);
    int (*mapMmio)(uint64_t address,uint32_t bytes);
};
using AddressSpace=void*;
struct AddressSpaceOps {
    AddressSpace (*kernel)();
    AddressSpace (*create)(void* image,uint32_t bytes,uint32_t writable,void* stack,uint32_t stackBytes,uint32_t reserved);
    bool (*destroy)(AddressSpace);
    uint32_t (*residentKiB)(AddressSpace);
};
struct ExecutionOps {
    // Saved stack and FP buffers are backend-owned machine contexts. They are
    // opaque here, not portable x86 register frames or user-visible addresses.
    void (*switchContext)(void** save,void* restore,void* oldFp,void* newFp,AddressSpace);
    unsigned (*initializeFp)(void*);
    void (*initializeUser)();
    bool (*setKernelStack)(uint64_t);
    void (*enterUser)(uint64_t entry,uint64_t stack); // success never returns
};
struct PowerOps {
    void (*discover)();
    power::Status (*status)();
    bool (*request)(uint32_t mode);
    void (*cancel)();
    void (*finalize)();
};
// Owned boot context is supplied by the backend and stays alive until
// runKernel returns. On a failed start, that operation rolls back its own
// partial resources; common code unwinds completed stages in reverse order.
struct BootOps {
    bool (*prepareInterrupts)(void*);
    bool (*prepareMemory)(void*);
    bool (*startVirtualMemory)(void*);
    bool (*startClock)(void*);
    bool (*startTimer)(void*);
    bool (*startDiagnostics)(void*);
    bool (*startTasks)(void*);
    void (*discoverDevices)(void*);
    void (*bootMounts)(void*,const DriveMount*&,size_t&);
    void (*stopBackgroundTasks)(void*);
    bool (*releaseDevices)(void*);
    void (*stopInterrupts)(void*);
    void (*stopDiagnostics)(void*);
    bool (*finishTasks)(void*);
    bool (*releaseModules)(void*);
    bool (*stopVirtualMemory)(void*);
    bool (*memoryIdle)(void*);
};
struct Machine {
    uint32_t abi,bytes;
    Description description;
    const Platform* session;
    InterruptOps interrupt;
    MemoryOps memory;
    AddressSpaceOps addressSpaces;
    ExecutionOps execution;
    PowerOps power;
    uint32_t (*clockNow)();
    BootOps boot;
};
bool valid(const Machine&);
bool bind(const Machine&);
const Machine* active();
bool runKernel(const Machine&,void* context);
inline uint32_t ticks(){return active()->interrupt.schedulerTicks();}
inline uint32_t irqSave(){return active()->interrupt.save();}
inline void irqRestore(uint32_t token){active()->interrupt.restore(token);}
inline void idle(){active()->interrupt.idle();}
inline bool userRange(uint64_t address,uint32_t bytes,bool write){return active()->memory.userRange(address,bytes,write);}
inline power::Status powerStatus(){return active()->power.status();}
inline bool requestPower(uint32_t mode){return active()->power.request(mode);}
inline void cancelPower(){active()->power.cancel();}
}
