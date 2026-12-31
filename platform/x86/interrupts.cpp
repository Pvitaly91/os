#include "interrupts.hpp"
#include "pic.hpp"
#include "apic_runtime.hpp"
#include "physical.hpp"
#include "machine.h"
#include "io.h"
#include "clock_runtime.hpp"
#include "core/hal_clock.h"
#include "task_runtime.hpp"
#include "syscalls.hpp"
#include "virtual.hpp"
#include "smp_runtime.hpp"

extern "C" {
extern const uint32_t interrupt_entries[256];
uint32_t interrupt_probe();
}

namespace os::x86 {
namespace {
#pragma pack(push,1)
struct Gate {
    uint16_t low,selector;
    uint8_t zero,attributes;
    uint16_t high;
};
struct Idtr { uint16_t limit; uint32_t base; };
#pragma pack(pop)
static_assert(sizeof(Gate)==8 && sizeof(Idtr)==6,"IA-32 interrupt descriptors");
// See interrupt_common in isr.asm. User ESP/SS follow flags on CPL change.
struct Frame {
    uint32_t gs,fs,es,ds;
    uint32_t edi,esi,ebp,savedEsp,ebx,edx,ecx,eax;
    uint32_t vector,error,eip,cs,flags;
};
static_assert(sizeof(Frame)==68,"IA-32 pushad and interrupt frame");
struct Ports {
    static uint8_t read(uint16_t p) { return in8(p); }
    static void write(uint16_t p,uint8_t v) { out8(p,v); }
};
using Pic=Pic8259<Ports>;
Pic pic{};
Gate* idt;
volatile InterruptStats counters{};
volatile bool probing,returned;
constexpr uint32_t rate=PitRate;
constexpr uint32_t divisor=PitDivisor;
static_assert(divisor>=2 && divisor<=65535,"PIT channel 0 divisor");

class MaskInterrupts {
    uint32_t flags;
public:
    MaskInterrupts() {
        uint32_t saved;
        __asm {
            pushfd
            cli
            pop saved
        }
        flags=saved;
    }
    ~MaskInterrupts() {
        if (flags&0x200) { __asm sti }
    }
};
int attach(unsigned line,IrqHandler handler) {
    MaskInterrupts lock;
    return apicActive()?apicAttach(line,handler):pic.attach(line,handler);
}
int detach(unsigned line,IrqHandler handler) {
    MaskInterrupts lock;
    return apicActive()?apicDetach(line,handler):pic.detach(line,handler);
}
void snapshot(InterruptStats* s) {
    if (!s) return;
    MaskInterrupts lock;
    *s={rate,counters.ticks,counters.keyboard,counters.mouse,
        counters.idle,counters.spurious,counters.unhandled};
}
void waitForInput(int (*ready)()) {
    if (!ready) return;
    for (;;) {
        __asm cli
        if (ready()) {
            __asm sti
            return;
        }
        if (waitScheduledInput(ready)) continue;
        ++counters.idle;
        // STI delays delivery until after HLT. No gap between the final
        // empty check and sleeping in which an input wakeup can be lost.
        __asm {
            sti
            hlt
        }
    }
}
void formatHex(char* s,uint32_t value) {
    for (int i=7;i>=0;--i,value>>=4) s[i]="0123456789ABCDEF"[value&15];
}
void hex(const char* label,uint32_t value) {
    char s[9];
    s[8]=0;
    formatHex(s,value);
    serial(label); serial(s);
}
__declspec(noreturn) void fault(const Frame& f) {
    __asm cli
    uint32_t address;
    __asm {
        mov eax,cr2
        mov address,eax
    }
    logNumber("PANIC exception vector=",f.vector);
    hex(" error=",f.error); hex(" EIP=",f.eip);
    hex(" CS=",f.cs); hex(" EFLAGS=",f.flags);
    if (f.vector==14) hex(" CR2=",address);
    serial("\r\n");
    // Avoid calling a potentially damaged driver or taking a filesystem lock.
    volatile auto* text=reinterpret_cast<volatile uint16_t*>(0xb8000);
    char msg[81]=" CPU halted   Vector 00000000   EIP 00000000   Error 00000000   See COM1";
    formatHex(msg+21,f.vector);
    formatHex(msg+36,f.eip);
    formatHex(msg+53,f.error);
    for (unsigned i=0;i<80;++i) text[i]=0x4f00|(msg[i] ? msg[i] : ' ');
    for (;;) { __asm hlt }
}
}

extern "C" void interrupt_dispatch(Frame* frame) {
    const unsigned v=frame->vector;
    if (v>=Pic::First && v<Pic::First+16) {
        const bool timer=apicActive()?apicDispatch(v-Pic::First,counters):(pic.dispatch(v-Pic::First,counters),v==Pic::First);
        // The PIC EOI has completed. A PIT handoff may suspend this frame
        // on the task stack; no device handler is left in service.
        if (timer) {pitClockInterrupt();timerPreempt(frame->eip,counters.ticks,frame->cs);}
        if(timer&&(frame->cs&3)==3){
            uint32_t address=0;
            auto& userFrame=*reinterpret_cast<UserFrame*>(frame);
            if(remoteUserSlice(userFrame,address)){
                if(frame->vector==0x80){__asm sti
                    frame->eax=userCall(frame->eax,frame->ebx);
                    __asm cli}
                else if(frame->vector!=SmpTimerVector&&frame->vector!=SmpWakeVector)
                    userFault(frame->vector,frame->error,address);
            }
        }
        return;
    }
    if(v==SmpStorageWakeVector&&apicActive()){smpStorageWake();return;}
    if(v==SmpSyncWakeVector&&apicActive()){smpSyncWake();return;}
    if(apicActive()&&v==apic::SpuriousVector){++counters.spurious;return;}
    if(apicActive()&&v==apic::ErrorVector){apicError(counters);return;}
    if (v==0x80 && probing && frame->cs==8 && !frame->error && (frame->flags&0x400)) {
        returned=true;
        return;
    }
    if (v==0x80 && (frame->cs&3)==3) {
        // User-mode services may take time (e.g. zeroing a heap block).
        // Allow device IRQs, but the scheduler defers displacement in kernel code.
        __asm sti
        frame->eax=userCall(frame->eax,frame->ebx);
        __asm cli
        uint32_t address=0;
        auto& userFrame=*reinterpret_cast<UserFrame*>(frame);
        // At most one remote slice per syscall return; AP syscall/fault is
        // forwarded to the existing validated BSP dispatcher.
        if(remoteUserSlice(userFrame,address)){
            if(frame->vector==0x80){__asm sti
                frame->eax=userCall(frame->eax,frame->ebx);
                __asm cli}
            else if(frame->vector!=SmpTimerVector&&frame->vector!=SmpWakeVector)
                userFault(frame->vector,frame->error,address);
        }
        return;
    }
    uint32_t address=0;
    if (v==14) {
        __asm {
            mov eax,cr2
            mov address,eax
        }
        if (vm::faultProbe(frame->eip,frame->error,address)) return;
    }
    if ((frame->cs&3)==3 && v<32 && v!=2 && v!=8 && v!=18 &&
        userFault(v,frame->error,address)) return;
    fault(*frame);
}

const OsInterrupts interrupts={attach,detach,waitForInput,snapshot};

bool prepareInterrupts(void* storage) {
    idt=static_cast<Gate*>(storage);
    __asm cli
    for (unsigned i=0;i<256;++i) {
        const uint32_t target=interrupt_entries[i];
        idt[i]={uint16_t(target),8,0,uint8_t(i==0x80 ? 0xee : 0x8e),uint16_t(target>>16)};
    }
    Idtr descriptor={sizeof(Gate)*256-1,reinterpret_cast<uint32_t>(idt)};
    __asm lidt descriptor
    pic.initialize();
    probing=true;
    const uint32_t ok=interrupt_probe();
    probing=false;
    if (!ok || !returned) { serial("IRQ ERROR return probe\r\n"); return false; }
    serial("IDT READY 256 IRET OK\r\n");
    return true;
}
static bool proveTimer(){
        const uint32_t before=counters.ticks,start=hal_clock_now();
        __asm sti
        for(unsigned n=0;uint32_t(counters.ticks-before)<2;++n)
            if(n>=10000000||hal_clock_now()-start>=100000000u){__asm cli
                return false;}
        __asm cli
        return true;
}

bool startTimer() {
    // PIT ch0, low then high, periodic rate generator. Channel 2 (audio)
    // and the free-running HPET used for ATA timeouts remain independent.
    out8(0x43,0x34);
    out8(0x40,uint8_t(divisor)); out8(0x40,uint8_t(divisor>>8));
    pitClockStarted();
    // Legacy PIC stays fully masked in APIC mode. Probe real PIT delivery
    // before trusting either controller; fallback happens before tasks/drivers.
    const bool firstApic=startApic();
    if(firstApic)apicClock();else pic.clock();
    bool ok=proveTimer();
    if(!ok&&firstApic){
        serial("APIC PIT PROBE FAILED; reverting to PIC\r\n");
        stopApic(true);pic.clock();ok=proveTimer();
    }
    if(!ok){pic.stop();serial("IRQ ERROR PIT timeout\r\n");return false;}
    serial(apicActive()?"IRQ CONTROLLER APIC/IOAPIC\r\n":"IRQ CONTROLLER PIC8259\r\n");
    __asm sti
    logNumber("IRQ READY PIT Hz=",rate);
    serial("\r\n");
    return true;
}
uint32_t timerTicks() { return counters.ticks; }
void idleInterrupt() {
    ++counters.idle;
    __asm {
        sti
        hlt
    }
}
void stopInterrupts() {
    __asm cli
    stopApic(false);pic.stop();
    logNumber("IRQ EXIT ticks=",counters.ticks);
    logNumber(" keyboard=",counters.keyboard);
    logNumber(" mouse=",counters.mouse);
    logNumber(" idle=",counters.idle);
    logNumber(" spurious=",counters.spurious);
    logNumber(" unhandled=",counters.unhandled);
    serial("\r\n");
}
}
