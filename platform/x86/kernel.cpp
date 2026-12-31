#include "machine.h"
#include "fs/fat.hpp"
#include "application_runtime.hpp"
#include "physical.hpp"
#include "task_runtime.hpp"
#include "smp_runtime.hpp"
#include "interrupts.hpp"
#include "virtual.hpp"
#include "clock_runtime.hpp"
#include "core/hal.hpp"
#include "core/wall_clock.hpp"
#include "io.h"
#include "device_runtime.hpp"
#include "ahci.hpp"
#include "nvme.hpp"
#include "power_runtime.hpp"
#include "boot_info.hpp"
#include "storage/trace.h"
#include "storage/partition.hpp"
#include <string.h>
inline void* operator new(size_t,void* p) noexcept{return p;}

extern "C" void task_switch(uint32_t**,uint32_t*,void*,void*,os::x86::vm::Directory);
extern "C" unsigned task_fpu_init(void*);
extern "C" void user_initialize(),user_kernel_stack(uint32_t);
extern "C" __declspec(noreturn) void user_enter(uint32_t,uint32_t);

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
    const uint32_t flags=os::hal::irqSave();uint32_t result=0;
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
    os::hal::irqRestore(flags);
    return result;
}
using namespace os;
using namespace os::x86;
struct BootContext {
    memory::PagePool pool{};
    alignas(8) uint8_t idt[256*8];
    DriveMount mounts[BLOCK_SLOTS]{};
#ifdef OS_IDE_TRACE
    void* trace=nullptr;
#endif
};
BootContext& boot(void* ctx){return *static_cast<BootContext*>(ctx);}
// Fixed-size slot storage is shared with the existing FAT drive-letter limit.
alignas(FatVolume) uint8_t ideVolumes[BLOCK_SLOTS][sizeof(FatVolume)];
bool mountBootPartition(BootContext& b,size_t& count,unsigned slot,BlockDevice& d,const partition::Entry& e,unsigned domain){
    if(slot>=BLOCK_SLOTS||block_bind_partition(slot,&d,e.first,e.count,e.readOnly)!=0)return false;
    if(block_configure_domain(slot,domain,1)!=0)return false;
    b.mounts[count++]={char('C'+slot),new(ideVolumes[slot]) FatVolume(uint8_t(slot))};
    return true;
}
// The loader identifies the OS partition by its GPT unique GUID, not by
// firmware enumeration order. A duplicate or missing GUID fails closed.
struct BootDisk {BlockDevice* disk;const char* label;unsigned domain;};
unsigned bootDisks(BootDisk (&disks)[BLOCK_SLOTS]){
    unsigned n=0;
    for(unsigned i=0;i<2;++i){auto* d=ide_device(i);if(d&&d->initialize(d)==0)disks[n++]={d,"IDE",0};}
    for(unsigned i=0;i<ahci::count()&&n<BLOCK_SLOTS;++i){auto* d=ahci::device(i);if(d&&d->initialize(d)==0){disks[n]={d,"AHCI",n+1};++n;};}
    for(unsigned i=0;i<nvme::count()&&n<BLOCK_SLOTS;++i){auto* d=nvme::device(i);if(d&&d->initialize(d)==0)disks[n++]={d,"NVME",0};}
    return n;
}
bool scanBoot(const BootDisk& disk,partition::Table& t,bool log=true){
    const auto rc=partition::scan(*disk.disk,t);
    if(log){serial(disk.label);serial(" PARTITION ");serial(partition::name(t.scheme));serial(rc==partition::Result::Ok?" OK\r\n":" REJECTED\r\n");}
    return rc==partition::Result::Ok;
}
void gptBootMounts(BootContext& b,size_t& count,const uint8_t* guid,const BootDisk* disks,unsigned n){
    unsigned matches=0,systemUnit=0,systemIndex=0;partition::Entry system{};
    for(unsigned i=0;i<n;++i){
        partition::Table t{};if(!scanBoot(disks[i],t)||t.scheme!=partition::Scheme::Gpt)continue;
        for(unsigned j=0;j<t.count;++j)if(!memcmp(t.entries[j].guid,guid,16)){++matches;systemUnit=i;systemIndex=j;system=t.entries[j];}
    }
    if(matches!=1||!partition::fatVolume(*disks[systemUnit].disk,system)||!mountBootPartition(b,count,0,*disks[systemUnit].disk,system,disks[systemUnit].domain)){
        serial("UEFI GPT SYSTEM PARTITION NOT UNIQUE OR UNAVAILABLE\r\n");return;
    }
    serial("UEFI GPT SYSTEM PARTITION MATCH C\r\n");
    unsigned slot=1;
    for(unsigned pass=0;pass<2;++pass)for(unsigned i=0;i<n&&slot<BLOCK_SLOTS;++i){
        if((i==systemUnit)!=(pass!=0))continue;
        partition::Table t{};if(!scanBoot(disks[i],t,false))continue;
        for(unsigned j=0;j<t.count&&slot<BLOCK_SLOTS;++j){
            if(i==systemUnit&&j==systemIndex)continue;
            const auto& e=t.entries[j];
            if(partition::fatVolume(*disks[i].disk,e)&&mountBootPartition(b,count,slot,*disks[i].disk,e,disks[i].domain))++slot;
        }
    }
    if(slot==1)b.mounts[count++]={'D',new(ideVolumes[1]) FatVolume(1)};
}
void bootMounts(void* ctx,const DriveMount*& mounts,size_t& count){
    auto& b=boot(ctx);count=0;BootDisk disks[BLOCK_SLOTS]{};const auto n=bootDisks(disks);
    if(const auto* info=bootInfo()){
        bool identified=false;for(auto byte:info->systemPartition)if(byte){identified=true;break;}
        if(identified){gptBootMounts(b,count,info->systemPartition,disks,n);mounts=b.mounts;return;}
    }
    unsigned extra=n>2?n:2;
    for(unsigned unit=0;unit<(n>2?n:2);++unit){
        bool first=true;
        if(unit<n){
            auto* d=disks[unit].disk;partition::Table t{};
            if(scanBoot(disks[unit],t))for(unsigned j=0;j<t.count;++j){
                const auto& e=t.entries[j];if(!partition::fatVolume(*d,e))continue;
                const auto slot=first?unit:extra;if(slot>=BLOCK_SLOTS)break;
                if(mountBootPartition(b,count,slot,*d,e,disks[unit].domain)){if(first)first=false;else ++extra;}
            }
        }
        if(first)b.mounts[count++]={char('C'+unit),new(ideVolumes[unit]) FatVolume(uint8_t(unit))};
    }
    mounts=b.mounts;
}
bool startDiagnostics(void* ctx){
#ifdef OS_IDE_TRACE
    auto& b=boot(ctx);
    b.trace=hal::active()->memory.allocate(trace_storage_bytes(),Owner::Kernel);
    if(!b.trace){serial("TRACE ERROR out of memory\r\n");return false;}
    trace_storage(b.trace);
#else
    (void)ctx;
#endif
    return true;
}
void stopDiagnostics(void* ctx){
#ifdef OS_IDE_TRACE
    auto& b=boot(ctx);
    if(b.trace){trace_dump();trace_storage(nullptr);hal::active()->memory.release(b.trace,Owner::Kernel);b.trace=nullptr;}
#else
    (void)ctx;
#endif
}
bool userAddress(uint64_t address,uint32_t bytes,bool write){
    return address<=UINT32_MAX&&vm::userRange(uint32_t(address),bytes,write);
}
int mapPhysical(uint64_t address,uint32_t bytes){
    return address<=UINT32_MAX?vm::mapMmio(uint32_t(address),bytes):0;
}
int sessionMmio(uint32_t address,uint32_t bytes){return hal::active()->memory.mapMmio(address,bytes);}
Platform platform{loadModule,serial,beforeInput,&appMemory,&videoMemory,&runtime,&interrupts,
    sessionMmio,readClock,moduleLoadStatus,reportDriver,reportMountedDevices,matchDriver,driverResources,
    claimDma,releaseDma,&usbHostApi,usbBound,usbDetach,mapOwnedMmio,pollUsbInput,usbInputReady,
    usbMousePresent,usbPointerFlags,hal::cancelPower,nullptr,
    [](const driver::Spec& spec,uint32_t id)->driver::Attempt{return (spec.id==module::Id::BootNvme?nvme::ready(id):ahci::ready(id))?driver::Attempt{driver::Loaded,user::Ok}:driver::Attempt{driver::InitFailed,user::Unavailable};}};
hal::Machine machine{
    hal::Abi,sizeof(hal::Machine),
    {hal::Architecture::X86,hal::Firmware::Bios,32,memory::PageSize,
        hal::UserIsolation|hal::VirtualMemory|hal::Preemption|hal::PortIo,"x86 BIOS"},
    &platform,
    {saveInterrupts,restoreInterrupts,idleInterrupt,timerTicks},
    {allocate,release,userAddress,mapPhysical},
    {
        []()->hal::AddressSpace{return vm::kernel();},
        [](void* image,uint32_t bytes,uint32_t writable,void* stack,uint32_t stackBytes,uint32_t reserved)->hal::AddressSpace{
            return vm::create(image,bytes,writable,stack,stackBytes,reserved);
        },
        [](hal::AddressSpace dir){return vm::destroy(static_cast<vm::Directory>(dir));},
        [](hal::AddressSpace dir){return vm::residentKiB(static_cast<vm::Directory>(dir));}
    },
    {
        [](void** save,void* restore,void* oldFp,void* newFp,hal::AddressSpace dir){
            task_switch(reinterpret_cast<uint32_t**>(save),static_cast<uint32_t*>(restore),oldFp,newFp,static_cast<vm::Directory>(dir));
        },
        task_fpu_init,user_initialize,
        [](uint64_t stack){if(stack>UINT32_MAX)return false;user_kernel_stack(uint32_t(stack));return true;},
        [](uint64_t entry,uint64_t stack){if(entry<=UINT32_MAX&&stack<=UINT32_MAX)user_enter(uint32_t(entry),uint32_t(stack));}
    },
    {initPower,powerStatus,setPowerMode,cancelPowerMode,finishPower},
    clockNow,
    {
        [](void* ctx){return prepareInterrupts(boot(ctx).idt);},
        [](void* ctx){return initMemory(boot(ctx).pool);},
        [](void*){return vm::initialize();},
        [](void*){return startClock();},
        [](void*){return startTimer();},
        startDiagnostics,
        [](void*){if(!initTasks())return false;startSmp();return true;},
        [](void*){discoverDevices();},
        bootMounts,
        [](void*){stopBackgroundTasks();},
        [](void*){return releaseDevices();},
        [](void*){stopSmp();stopInterrupts();},
        stopDiagnostics,
        [](void*){return tasksIdle();},
        [](void*){return releaseResidentModules();},
        [](void*){return vm::shutdown();},
        [](void*){return memoryIdle();}
    }
};
}

extern "C" int run_system(){
    BootContext context{};
    if(const auto* info=os::x86::bootInfo()){
        machine.description.firmware=os::hal::Firmware::Uefi;
        machine.description.name="x86 UEFI";
        platform.firmwareDisplay=&info->framebuffer;
    }
    return os::hal::runKernel(machine,&context);
}
