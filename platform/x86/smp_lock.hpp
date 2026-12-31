#pragma once
#include "clock_runtime.hpp"

namespace os::x86 {
// x86 XCHG with a memory operand is atomic, including on older x86 CPUs.
inline uint32_t atomicExchange(volatile uint32_t& value,uint32_t next){
    uint32_t* p=const_cast<uint32_t*>(&value);uint32_t old;
    __asm {mov ecx,p
        mov eax,next
        xchg eax,[ecx]
        mov old,eax}
    return old;
}
struct SpinLock {
    volatile uint32_t value=0;
    bool tryLock(){return !atomicExchange(value,1);}
    void lock(){while(atomicExchange(value,1)){while(value){__asm {rep nop}}}}
    void unlock(){atomicExchange(value,0);}
};
// AP trap callers already have IF clear. Never wait for a BSP-owned lock:
// BSP may be waiting for this AP to leave its user address space.
class TrySpinGuard {
    SpinLock& lock;
    bool held;
public:
    explicit TrySpinGuard(SpinLock& l):lock(l),held(l.tryLock()){}
    ~TrySpinGuard(){if(held)lock.unlock();}
    explicit operator bool() const{return held;}
    TrySpinGuard(const TrySpinGuard&)=delete;
    TrySpinGuard& operator=(const TrySpinGuard&)=delete;
};
// Use only for bounded metadata operations: never wait on another CPU,
// enter the scheduler, or perform device/virtual-memory I/O while held.
class IrqSpinGuard {
    SpinLock& lock;
    uint32_t flags=0;
    bool enabled;
public:
    IrqSpinGuard(SpinLock& l,bool active):lock(l),enabled(active){
        if(enabled){flags=saveInterrupts();lock.lock();}
    }
    ~IrqSpinGuard(){if(enabled){lock.unlock();restoreInterrupts(flags);}}
    IrqSpinGuard(const IrqSpinGuard&)=delete;
    IrqSpinGuard& operator=(const IrqSpinGuard&)=delete;
};
}
