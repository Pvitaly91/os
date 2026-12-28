#include "machine.h"
#include "fs/fat.hpp"
#include "application_runtime.hpp"
#include "physical.hpp"
#include "task_runtime.hpp"
#include "interrupts.hpp"
#include "virtual.hpp"
#include "hpet.h"
#include "core/session.hpp"
#include "core/wall_clock.hpp"
#include "io.h"
#include "storage/trace.h"

namespace {
using os::memory::Owner;
void beforeInput() { trace_dump(); }
uint8_t cmos(uint8_t reg) {out8(0x70,uint8_t(reg|0x80));return in8(0x71);}
struct RtcSample {uint8_t minute,hour,day,month,year,status;};
bool rtcSample(RtcSample& s) {
    if(cmos(0x0a)&0x80)return false;
    s={cmos(2),cmos(4),cmos(7),cmos(8),cmos(9),cmos(0x0b)};
    return !(cmos(0x0a)&0x80);
}
uint32_t readClock() {
    uint32_t flags,result=0;
    __asm {pushfd
           cli
           pop flags}
    for(unsigned i=0;i<4;++i) {
        RtcSample a{},b{};
        if(!rtcSample(a) || !rtcSample(b) || a.minute!=b.minute || a.hour!=b.hour ||
           a.day!=b.day || a.month!=b.month || a.year!=b.year || a.status!=b.status)continue;
        if(!(cmos(0x0d)&0x80))break;
        const bool binary=(a.status&4)!=0,pm=(a.hour&0x80)!=0;
        const auto decode=[&](unsigned n){return binary?n:(n&15)+10*(n>>4);};
        unsigned hour=decode(a.hour&0x7f);
        if(!(a.status&2)){if(hour<1 || hour>12)break;hour=hour%12+(pm?12:0);}
        result=os::clock::pack(2000+decode(a.year),decode(a.month),decode(a.day),hour,decode(a.minute));
        break;
    }
    out8(0x70,0x0d); // restore normal NMI access
    if(flags&0x200){__asm sti}
    return result;
}
}

extern "C" int run_system() {
    os::memory::PagePool pool{};
    __declspec(align(8)) uint8_t idt[256*8];
    uint32_t biosLimit=uint32_t(*reinterpret_cast<volatile const uint16_t*>(0x413))<<10;
    const uint32_t ebda=uint32_t(*reinterpret_cast<volatile const uint16_t*>(0x40e))<<4;
    if (ebda && ebda<biosLimit) biosLimit=ebda;
    os::x86::initApplicationLoader(biosLimit);
    if (!os::x86::prepareInterrupts(idt) || !os::x86::initMemory(pool) ||
        !os::x86::vm::initialize()) return 0;
    if (!hpet_start()) { serial("HPET unavailable\r\n"); os::x86::vm::shutdown(); return 0; }
    if (!os::x86::startTimer()) { os::x86::vm::shutdown(); return 0; }
#ifdef OS_IDE_TRACE
    // Keep both diagnostic rings out of the 64 KiB boot image.
    void* trace=os::x86::allocate(trace_storage_bytes(),Owner::Kernel);
    if (!trace) {
        serial("TRACE ERROR out of memory\r\n");
        os::x86::stopInterrupts();
        os::x86::vm::shutdown();
        return 0;
    }
    trace_storage(trace);
#endif
    if (!os::x86::initTasks()) {
#ifdef OS_IDE_TRACE
        trace_storage(nullptr);
        os::x86::release(trace,Owner::Kernel);
#endif
        os::x86::stopInterrupts();
        os::x86::vm::shutdown();
        return 0;
    }
    bind_ide();
    os::FatVolume c(0),d(1);
    const os::Platform platform{os::x86::loadModule,serial,beforeInput,
        &os::x86::appMemory,&os::x86::videoMemory,&os::x86::runtime,&os::x86::interrupts,os::x86::vm::mapMmio,readClock,os::x86::moduleLoadStatus};
    const os::DriveMount mounts[]={{'C',&c},{'D',&d}};
    int rc=os::runSession(platform,mounts,sizeof mounts/sizeof mounts[0]);
    os::x86::stopBackgroundTasks();
    os::x86::stopInterrupts();
#ifdef OS_IDE_TRACE
    trace_dump();
    trace_storage(nullptr);
    os::x86::release(trace,Owner::Kernel);
#endif
    const bool tasksOk=os::x86::tasksIdle();
    const bool vmOk=os::x86::vm::shutdown();
    return os::x86::memoryIdle() && tasksOk && vmOk && rc;
}
