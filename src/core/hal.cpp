#include "core/hal.hpp"

namespace os::hal {
namespace {
const Machine* current=nullptr;
}
bool valid(const Machine& m){
    if(m.abi!=Abi||m.bytes!=sizeof(Machine))return false;
    const auto& d=m.description;
    if(!d.name||!*d.name||d.pageBytes<4096||d.pageBytes&(d.pageBytes-1))return false;
    if(d.architecture<Architecture::X86||d.architecture>Architecture::Arm64||
       d.firmware<Firmware::Bios||d.firmware>Firmware::Other)return false;
    if(d.addressBits!=((d.architecture==Architecture::X86||d.architecture==Architecture::Arm32)?32u:64u))return false;
    if(!m.session||!m.session->log||!m.session->load||!m.session->appMemory||
       !m.session->videoMemory||!m.session->tasks||!m.session->interrupts)return false;
    const auto& i=m.interrupt;const auto& r=m.memory;const auto& p=m.power;const auto& b=m.boot;
    const auto& a=m.addressSpaces;const auto& e=m.execution;
    return i.save&&i.restore&&i.idle&&i.schedulerTicks&&r.allocate&&r.release&&r.userRange&&r.mapMmio&&
        a.kernel&&a.create&&a.destroy&&a.residentKiB&&e.switchContext&&e.initializeFp&&e.initializeUser&&e.setKernelStack&&e.enterUser&&
        p.discover&&p.status&&p.request&&p.cancel&&p.finalize&&m.clockNow&&
        b.prepareInterrupts&&b.prepareMemory&&b.startVirtualMemory&&b.startClock&&b.startTimer&&
        b.startDiagnostics&&b.startTasks&&b.discoverDevices&&b.bootMounts&&b.stopBackgroundTasks&&
        b.releaseDevices&&b.stopInterrupts&&b.stopDiagnostics&&b.finishTasks&&b.releaseModules&&
        b.stopVirtualMemory&&b.memoryIdle;
}
bool bind(const Machine& m){
    // A live kernel cannot swap backends underneath interrupts or DMA.
    if(current)return current==&m;
    if(!valid(m))return false;
    current=&m;return true;
}
const Machine* active(){return current;}
}

extern "C" uint32_t hal_clock_now(){const auto* m=os::hal::active();return m?m->clockNow():0;}
extern "C" void hal_finish_power(){if(const auto* m=os::hal::active())m->power.finalize();}
