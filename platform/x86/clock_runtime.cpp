#include "clock_runtime.hpp"
#include "core/hal_clock.hpp"
#include "power_runtime.hpp"
#include "interrupts.hpp"
#include "virtual.hpp"
#include "machine.h"
#include "physical.hpp"
#include "io.h"
#include "smp_lock.hpp"

namespace os::x86 {
namespace {
volatile uint32_t* hpet=nullptr;
uint32_t hpetPeriod=0,hpetLast=0;
hal::ClockScale hpetScale{},pitScale{};
hal::DownCounter pitCounter{};
bool pitReady=false;
SpinLock clockLock;
uint32_t phase(){
    out8(0x43,0); // latch channel 0, do not disturb speaker channel 2
    const uint32_t lo=in8(0x40),hi=in8(0x40);
    const uint32_t count=(hi<<8)|lo;
    return count&&count<=PitDivisor?PitDivisor-count:0;
}
}
uint32_t saveInterrupts(){
    uint32_t flags;
    __asm {pushfd
           cli
           pop flags}
    return flags;
}
void restoreInterrupts(uint32_t flags){
    if(flags&0x200){__asm sti}
    else {__asm cli}
}
bool startClock(){
    const uint32_t address=firmwareHpet();
    if(address&&vm::mapMmio(address,4096)){
        auto p=reinterpret_cast<volatile uint32_t*>(address);
        const auto cap=p[0],period=p[1];
        if(cap!=0xffffffffu&&cap&&period&&period<=100000000u){
            p[4]=(p[4]&~2u)|1u;
            const auto first=p[60];
            for(unsigned i=0;i<100000u;++i)if(p[60]!=first){
                hpet=p;hpetPeriod=period;hpetLast=p[60];
                logNumber("HAL CLOCK HPET periodFs=",period);serial("\r\n");
                return true;
            }
        }
    }
    serial("HAL CLOCK PIT fallback\r\n");
    return true; // initialized by the mandatory periodic timer
}
bool hpetActive(){return hpet!=nullptr;}
void pitClockStarted(){
    if(hpet)return;
    const auto flags=saveInterrupts();
    pitCounter.reset(phase(),timerTicks());pitReady=true;
    restoreInterrupts(flags);
}
uint32_t clockNow(){
    // Common QEMU/10 ns hardware takes the original one-register fast path.
    if(hpet&&hpetPeriod==10000000u)return hpet[60];
    if(!hpet&&!pitReady)return 0;
    const auto flags=saveInterrupts();clockLock.lock();
    uint32_t result;
    if(hpet){
        const uint32_t raw=hpet[60],delta=raw-hpetLast;hpetLast=raw;
        result=hpetScale.advance(delta,hpetPeriod,10000000u);
    }else{
        const auto p=phase(),irq=timerTicks();
        result=pitScale.advance(pitCounter.sample(p,irq,PitDivisor),hal::ClockHz /* 10 ns */,PitInputHz);
    }
    clockLock.unlock();restoreInterrupts(flags);return result;
}
void pitClockInterrupt(){
    // Sample the fallback at least once per delivered tick, even while idle.
    if(!hpet&&pitReady)(void)clockNow();
}
}
