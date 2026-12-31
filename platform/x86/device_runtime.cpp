#include "core/hal.hpp"
#include "clock_runtime.hpp"
#include "power_runtime.hpp"
#include "device_runtime.hpp"
#include "ahci.hpp"
#include "nvme.hpp"
#include "core/device_registry.hpp"
#include "core/usb_controller.hpp"
#include "core/usb_hub.hpp"
#include "core/usb_hid.hpp"
#include "core/usb_mass_storage.hpp"
#include "fs/fat.hpp"
extern "C" void storage_checkpoint(int);
inline void* operator new(size_t,void* p) noexcept{return p;}
#include "physical.hpp"
#include "virtual.hpp"
#include "machine.h"
#include "io.h"
#include "storage/block.h"
#include "storage/partition.hpp"
#include "core/session.hpp"
#include "interrupts.hpp"
#include "apic_runtime.hpp"
#include "smp_runtime.hpp"

#include "application_runtime.hpp"

namespace os::x86 {
namespace {
using namespace device;
Registry records;
resource::Ledger resources;usb::Manager usbHosts;
pnp::Tracker plugAndPlay;
usb::hid::Input usbHidInput;
#include "usb_root_probe.inc"
bool pciAvailable=false,live=false;
uint32_t suspendedNetwork=0,suspendedBar=0;
void* alloc(uint32_t n){return allocate(n,memory::Owner::Kernel);}
void free(void* p){release(p,memory::Owner::Kernel);}
void detachRootProbe(uint32_t id){
    for(auto** p=&rootProbes;*p;p=&(*p)->next)if((*p)->probe.owner==id){
        auto* n=*p;*p=n->next;n->probe.detached();free(n);return;
    }
}
void attachRootProbe(uint32_t id,uint32_t type){
    detachRootProbe(id);auto* n=static_cast<ProbeNode*>(alloc(sizeof(ProbeNode)));if(!n)return;
    *n={};n->next=rootProbes;n->probe.attach(id,usbHosts.handleForId(id),usbHosts.portsForId(id));
    n->probe.type=type;rootProbes=n;
}
bool add(const Record& r){return records.add(r,alloc,free);}
uint32_t readPort(uint16_t p){
    uint32_t v;
    __asm {mov dx,p
           in eax,dx
           mov v,eax}
    return v;
}
void writePort(uint16_t p,uint32_t v){
    __asm {mov dx,p
           mov eax,v
           out dx,eax}
}
uint32_t pciRead(uint32_t bdf,unsigned offset){
    writePort(0xcf8,0x80000000u|(bdf<<8)|offset);
    return readPort(0xcfc);
}
void pciWrite(uint32_t bdf,unsigned offset,uint32_t value){
    writePort(0xcf8,0x80000000u|(bdf<<8)|offset);writePort(0xcfc,value);
}
void pciCommand(uint32_t bdf,uint16_t value){
    writePort(0xcf8,0x80000000u|(bdf<<8)|4);out16(0xcfc,value);
}
void observe(uint32_t owner,uint32_t kind,uint64_t base,uint64_t size,uint32_t flags,uint32_t slot=0){
    resources.observe({owner,kind,flags,slot,base,size},alloc,free);
}
void reserveLegacy(){
    using namespace resource;
    observe(Pic,Io,0x20,2,Fixed);observe(Pic,Io,0xa0,2,Fixed,1);
    if(apicActive()){observe(LocalApic,Mmio,apicLocalAddress(),4096,Fixed);
        for(unsigned i=0;i<apicIoCount();++i){uint32_t a,g,p;if(apicIoInfo(i,a,g,p))observe(IoApicBase+i,Mmio,a,4096,Fixed);}}
    observe(Pit,Io,0x40,4,Fixed);observe(Pit,Irq,0,1,Fixed);
    observe(Pic,Irq,2,1,Fixed);
    observe(Ps2Keyboard,Io,0x60,1,Fixed);observe(Ps2Keyboard,Io,0x64,1,Fixed,1);
    observe(Ps2Keyboard,Irq,1,1,Fixed);observe(Ps2Mouse,Irq,12,1,Fixed);
    observe(Speaker,Io,0x61,1,Fixed);
    observe(PrimaryIde,Io,0x1f0,8,Fixed);observe(PrimaryIde,Io,0x3f6,1,Fixed,1);
    observe(PrimaryIde,Irq,14,1,Fixed);
    observe(Vga,Io,0x3b0,0x30,Fixed);observe(Vga,Io,0x1ce,2,Fixed,1);
    observe(Vga,Mmio,0xa0000,0x20000,Fixed);
    if(firmwareHpet())observe(Hpet,Mmio,firmwareHpet(),0x400,Fixed);
    // Platform infrastructure: RTC, DMA controllers, serial, PCI config.
    observe(BootCpu,Io,0x70,2,Fixed);observe(BootCpu,Io,0,0x10,Fixed,1);
    observe(BootCpu,Io,0x80,0x10,Fixed,2);observe(BootCpu,Io,0xc0,0x20,Fixed,3);
    observe(BootCpu,Io,0x3f8,8,Fixed,4);observe(BootCpu,Io,0xcf8,8,Fixed,5);
}
void describeUsb(const Record& r){
    if(r.kind!=Usb||r.bus!=Pci)return;
    serial("USB CONTROLLER ");serial(usb_controller_name(usb_pci_type(r.pciClass)));
    logNumber(" id=",r.id);logNumber(" bdf=",r.bdf);
    serial(" (detected, no HCD binding)\r\n");
}
bool usbResources(const Record& r){
    return !(records.catalog().flags&Incomplete)&&usb::resourceReady(r,resources);
}
void observePci(const Record& r,uint32_t assigned=0){
    using namespace resource;
    if(r.flags&PciIrqHint)observe(r.id,Irq,r.irq,1,Firmware|Hint);
    for(unsigned i=0;i<r.barCount;++i){
        const auto raw=r.bars[i];if(!raw||raw==UINT32_MAX)continue;
        const unsigned slot=i;
        uint64_t base=raw&~15u;
        const bool io=(raw&1)!=0;
        if(io)base=raw&~3u;
        else if((raw&6)==4&&i+1<r.barCount)base|=uint64_t(r.bars[++i])<<32;
        if(!base)continue;
        // Unknown BAR size: reserve the maximum naturally aligned extent;
        // never size-probe a device that may already be in use.
        uint64_t size=base&(~base+1);
        uint32_t flags=Firmware|Estimated;
        // UHCI PCI BAR4 has a standardized 32-byte I/O aperture.
        if(io&&usb_pci_type(r.pciClass)==USB_HC_UHCI&&slot==4&&!(base&31)){size=32;flags=assigned?Assigned:Firmware;}
                // QEMU standard VGA exposes a fixed 4 KiB BAR2 register aperture.
        // A firmware-assigned 64 KiB alignment does not make the BAR 64 KiB.
        if(!io&&r.pciId==0x11111234&&slot==2&&!(base&4095)){size=4096;flags=Firmware;}
        if(io&&r.pciId==0x813910ec&&slot==0&&!(base&255)){size=256;flags=assigned?Assigned:Firmware;}
        if(io&&r.pciId==0x70108086&&slot==4&&!(base&15)){size=16;flags=Firmware;}
        if(io&&r.pciId==0x71138086&&slot==4&&!(base&15)){size=16;flags=Firmware;}
        if(io&&base>=0x10000){resources.markIncomplete();continue;}
        observe(r.id,io?Io:Mmio,base,size,flags,slot);
    }
}
bool automaticIoWindow(){
    // Only a verified root PCI topology on the QEMU TCG i440FX profile.
    // No guessed allocation apertures on physical hardware or bridges.
    uint32_t features,vendorB,vendorC,vendorD;
    __asm {mov eax,1
           cpuid
           mov features,ecx}
    if(!(features&0x80000000u))return false;
    __asm {mov eax,0x40000000
           cpuid
           mov vendorB,ebx
           mov vendorC,ecx
           mov vendorD,edx}
    if(vendorB!=0x54474354||vendorC!=0x43544743||vendorD!=0x47435447)return false;
    bool host=false,isa=false;
    for(uint32_t i=0;i<records.catalog().count;++i){
        const auto& r=*records.at(i);if(r.bus!=Pci)continue;
        if((r.bdf>>8)||(r.pciClass>>16)==0x0604)return false;
        if(r.flags&PciIoDecode)for(unsigned j=0;j<r.barCount;++j)
            if(r.bars[j]==1)return false; // ambiguous already-enabled I/O BAR
        host|=r.bdf==0&&r.pciId==0x12378086;
        isa|=r.pciId==0x70008086;
    }
    return host&&isa&&!(records.catalog().flags&Incomplete);
}
bool assignPciIo(Record& r,unsigned slot,uint32_t size){
    using namespace resource;
    if(!automaticIoWindow()||slot>=r.barCount||r.bars[slot]!=1||
        resources.catalog().flags)return false;
    const auto prev=readPort(0xcf8);
    const bool result=[&](){
        const auto b=r.bdf,offset=16+4*slot;
        if(pciRead(b,0)!=r.pciId||pciRead(b,offset)!=1)return false;
        const uint16_t command=uint16_t(pciRead(b,4));
        if(command&7)return false; // no sizing of live I/O, memory or DMA
        pciWrite(b,offset,UINT32_MAX);
        const auto mask=pciRead(b,offset);
        pciWrite(b,offset,1);
        if(mask!=(~(size-1u)|1u)||pciRead(b,offset)!=1)return false;
        uint64_t address=0;
        if(!resources.firstFit(r.id,Io,0xc000,0xd000,size,size,address))return false;
        const resource::Record claim{r.id,Io,Assigned,slot,address,size};
        if(!resources.claim(claim,alloc,free))return false;
        const auto bar=uint32_t(address)|1;
        pciWrite(b,offset,bar);pciCommand(b,uint16_t(command|1));
        if(pciRead(b,0)!=r.pciId||pciRead(b,offset)!=bar||!(pciRead(b,4)&1)){
            // Restore only if the same function is still present.
            if(pciRead(b,0)==r.pciId){pciCommand(b,command);pciWrite(b,offset,1);}
            resources.remove(r.id,Io);return false;
        }
        r.bars[slot]=bar;r.flags|=PciIoDecode;
        logNumber("RESOURCE PCI IO ASSIGNED id=",r.id);logNumber(" base=",uint32_t(address));serial("\r\n");
        if(live)plugAndPlay.publish();
        return true;
    }();
    writePort(0xcf8,prev);return result;
}
bool prepareUsbMmio(Record& r){
    using namespace resource;
    const bool wide=r.barCount>1&&usb_pci_type(r.pciClass)==USB_HC_XHCI&&(r.bars[0]&15)==4&&r.bars[1]==0;
    const uint32_t attrs=wide?4u:0u;
    if(!r.barCount||(r.bars[0]&15)!=attrs||resources.catalog().flags)return false;
    auto prev=readPort(0xcf8);
    bool ok=[&](){
        const auto b=r.bdf,raw=r.bars[0],bar=raw&~15u;
        if(pciRead(b,0)!=r.pciId||pciRead(b,16)!=raw||(wide&&pciRead(b,20)))return false;
        const uint16_t cmd=uint16_t(pciRead(b,4));
        serial(usb_controller_name(usb_pci_type(r.pciClass)));logNumber(" PCI BAR=",bar);logNumber(" cmd=",cmd);serial("\r\n");
        // Never size an active physical DMA engine. QEMU's verified root
        // topology permits boot ownership transfer and a bounded aperture.
        if((!bar||(cmd&4))&&!automaticIoWindow())return false;
        pciCommand(b,uint16_t(cmd&~6u));
        if(pciRead(b,4)&6){pciCommand(b,cmd);return false;}
        pciWrite(b,16,UINT32_MAX);if(wide)pciWrite(b,20,UINT32_MAX);const auto mask=pciRead(b,16),high=wide?pciRead(b,20):UINT32_MAX;pciWrite(b,16,raw);if(wide)pciWrite(b,20,0);
        const uint32_t size=~(mask&~15u)+1;
        serial(usb_controller_name(usb_pci_type(r.pciClass)));logNumber(" BAR MASK=",mask);logNumber(" size=",size);serial("\r\n");
        if((mask&15)!=attrs||high!=UINT32_MAX||size<(usb_pci_type(r.pciClass)==USB_HC_XHCI?4096u:256u)||(size&(size-1))||(bar&(size-1))||pciRead(b,16)!=raw||(wide&&pciRead(b,20))){
            pciCommand(b,cmd);return false;
        }
        uint64_t addr=bar;
        if(bar){
            if(!resources.refine({r.id,Mmio,Firmware,0,addr,size})&&!resources.usable(r.id,Mmio,0)){
                serial(usb_controller_name(usb_pci_type(r.pciClass)));serial(" BAR RESOURCE CONFLICT\r\n");
                // A firmware BAR may be inside another device's pessimistic
                // estimated extent. Relocate only inside verified QEMU PCI
                // aperture, while DMA and memory decode remain disabled.
                if(!automaticIoWindow()||
                   !resources.firstFit(r.id,Mmio,0xfeb00000u,0xfec00000u,size,size,addr)){
                    pciCommand(b,cmd);return false;
                }
                // Preserve the previous observation for rollback.
                if(!resources.relocateEstimate({r.id,Mmio,Assigned,0,addr,size},bar)){
                    pciCommand(b,cmd);return false;
                }
                pciWrite(b,16,uint32_t(addr)|attrs);
            }
        }else{
            if(!resources.firstFit(r.id,Mmio,0xfeb00000u,0xfec00000u,size,size,addr)||
               !resources.claim({r.id,Mmio,Assigned,0,addr,size},alloc,free)){
                pciCommand(b,cmd);return false;
            }
            pciWrite(b,16,uint32_t(addr)|attrs);
        }
        pciCommand(b,uint16_t((cmd&~4u)|2));
        if(pciRead(b,16)!=(uint32_t(addr)|attrs)||(wide&&pciRead(b,20))||!(pciRead(b,4)&2)){
            pciCommand(b,uint16_t(cmd&~6u));pciWrite(b,16,raw);pciCommand(b,cmd);
                        if(addr!=bar){
                resources.remove(r.id,Mmio);
                if(bar)observe(r.id,Mmio,bar,uint64_t(bar)&(~uint64_t(bar)+1),Firmware|Estimated);
            }
            return false;
        }
        r.bars[0]=uint32_t(addr)|attrs;r.flags|=PciMemoryDecode;
        serial("RESOURCE ");serial(usb_controller_name(usb_pci_type(r.pciClass)));logNumber(" MMIO READY id=",r.id);logNumber(" base=",uint32_t(addr));logNumber(" bytes=",size);serial("\r\n");
        if(live)plugAndPlay.publish();return true;
    }();
    writePort(0xcf8,prev);return ok;
}
bool resumeNetworkIo(Record& r){
    if(suspendedNetwork!=r.id||suspendedBar!=r.bars[0]||
       !resources.usable(r.id,resource::Io,0))return false;
    const auto prev=readPort(0xcf8);
    const bool ok=[&](){
        if(pciRead(r.bdf,0)!=r.pciId||pciRead(r.bdf,16)!=suspendedBar)return false;
        const uint16_t command=uint16_t(pciRead(r.bdf,4));
        if(command&4)return false;
        pciCommand(r.bdf,uint16_t(command|1));
        return (pciRead(r.bdf,4)&1)!=0;
    }();
    writePort(0xcf8,prev);
    if(ok){
        r.flags|=PciIoDecode;suspendedNetwork=suspendedBar=0;
        logNumber("RESOURCE PCI IO RESUMED id=",r.id);serial("\r\n");
        plugAndPlay.publish();
    }
    return ok;
}
void suspendConflictedNetwork(){
    for(uint32_t i=0;i<records.catalog().count;++i){
        const auto& r=*records.at(i);
        if(r.bus!=Pci||r.pciId!=0x813910ec||r.state!=Ready||
           r.driver!=uint32_t(module::Id::Network)||resources.usable(r.id,resource::Io,0))continue;
        // Revoke decoding and bus mastering by PCI config first. The
        // network stop callback then sees no owned port and never touches it.
        if(pciRead(r.bdf,0)==r.pciId&&pciRead(r.bdf,16)==r.bars[0]){
            const auto command=uint16_t(pciRead(r.bdf,4));
            pciCommand(r.bdf,uint16_t(command&~5u));
            if(pciRead(r.bdf,4)&5)continue;
            suspendedNetwork=r.id;suspendedBar=r.bars[0];
            auto* current=records.find(r.id);
            current->flags&=~PciIoDecode;
            disconnectDriver(r.id);
            current->state=ResourcesPending;current->flags&=~Polled;
            logNumber("RESOURCE PCI IO CONFLICT id=",r.id);serial("\r\n");
            plugAndPlay.publish();
        }
    }
}
Record legacy(uint32_t id,Kind kind,Bus bus,uint32_t state,uint32_t driver=0,
              uint32_t irq=NoIrq,uint32_t port=0,uint32_t aux=0,uint32_t flags=0){
    Record r{};r.id=id;r.kind=kind;r.bus=bus;r.state=state;r.driver=driver;r.irq=irq;
    r.port=port;r.auxPort=aux;r.flags=flags;return r;
}
}
bool disableBootStorage(uint32_t owner){
    auto* r=records.find(owner);if(!r)return false;
    const auto prev=readPort(0xcf8);
    if(pciRead(r->bdf,0)!=r->pciId){writePort(0xcf8,prev);return false;}
    pciCommand(r->bdf,uint16_t(pciRead(r->bdf,4)&~4u));
    const bool ok=!(pciRead(r->bdf,4)&4);writePort(0xcf8,prev);return ok;
}
bool enableNvmeDma(uint32_t owner){
    auto* r=records.find(owner);if(!r)return false;
    const auto prev=readPort(0xcf8);
    if(pciRead(r->bdf,0)!=r->pciId){writePort(0xcf8,prev);return false;}
    // Polling-only NVMe: disable any MSI/MSI-X enable left by firmware.
    if(pciRead(r->bdf,4)&(1u<<20)){
        uint32_t seen[8]{};unsigned off=pciRead(r->bdf,0x34)&255;
        while(off){
            if(off<0x40||off>0xfc||(off&3)||(seen[off/32]&(1u<<(off%32)))){writePort(0xcf8,prev);return false;}
            seen[off/32]|=1u<<(off%32);const auto cap=pciRead(r->bdf,off);const unsigned id=cap&255;
            const uint32_t mask=id==5?1u<<16:id==0x11?1u<<31:0u;
            if(mask&&(cap&mask)){
                writePort(0xcf8,0x80000000u|(r->bdf<<8)|off);out16(0xcfe,uint16_t((cap&~mask)>>16));
                if(pciRead(r->bdf,off)&mask){writePort(0xcf8,prev);return false;}
            }
            off=(cap>>8)&255;
        }
    }
    pciCommand(r->bdf,uint16_t(pciRead(r->bdf,4)|6u|0x400u));
    const bool ok=(pciRead(r->bdf,4)&6)==6;writePort(0xcf8,prev);return ok;
}
bool bootStorageDma(uint32_t owner,unsigned port,uint32_t base,uint32_t bytes){
    return physicalOwnedPages(base,memory::Owner::Kernel)>=bytes/4096 &&
        resources.claim({owner,resource::DmaBuffer,resource::Assigned,port,base,bytes},alloc,free);
}
void discoverBootStorage(){
    using namespace resource;
    const auto n=records.catalog().count;
    for(unsigned i=0;i<n;++i){
        const auto* entry=records.at(i);if(!entry)continue;const auto r=*entry;if(r.bus!=Pci||r.barCount!=6)continue;
        const bool nv=(r.pciClass>>8)==0x010802;if(!nv&&(r.pciClass>>8)!=0x010601)continue;
        const unsigned slot=nv?0:5,offset=16+4*slot;
        const auto raw=r.bars[slot],base=raw&~15u;const bool wide=(raw&6)==4;
        if(nv&&wide&&r.bars[1]){serial("NVME BAR ABOVE 4G UNSUPPORTED BY IA32 MMIO\r\n");continue;}
        if(!base||(raw&1)||((raw&6)!=0&&!wide)||(wide&&(slot==5||r.bars[slot+1]))||(base&4095))continue;
        // Firmware has finished all disk I/O. Disable decode and bus mastering
        // during BAR sizing; never relocate a boot controller.
        const auto saved=readPort(0xcf8);const auto cmd=uint16_t(pciRead(r.bdf,4));
        pciCommand(r.bdf,uint16_t(cmd&~6u));
        if(pciRead(r.bdf,4)&6){writePort(0xcf8,saved);continue;}
        pciWrite(r.bdf,offset,UINT32_MAX);if(wide)pciWrite(r.bdf,offset+4,UINT32_MAX);
        const auto mask=pciRead(r.bdf,offset),maskHigh=wide?pciRead(r.bdf,offset+4):UINT32_MAX;
        pciWrite(r.bdf,offset,raw);if(wide)pciWrite(r.bdf,offset+4,0);
        const uint32_t bytes=~(mask&~15u)+1;
        const bool valid=(mask&15)==(raw&15)&&maskHigh==UINT32_MAX&&bytes>=(nv?8192u:4096u)&&!(bytes&(bytes-1))&&!(base&(bytes-1))&&
            uint64_t(base)+bytes<=0x100000000ull&&pciRead(r.bdf,offset)==raw&&(!wide||!pciRead(r.bdf,offset+4));
                // Resolve conservative BAR estimates of inactive neighboring functions.
        // Only probe 32-bit memory BARs with bus mastering already disabled.
        if(valid)for(unsigned j=0;j<resources.catalog().count;++j){
            resource::Record x{};
            if(!resources.read(j,x)||x.owner==r.id||x.kind!=Mmio||!(x.flags&Estimated)||
                x.base>=uint64_t(base)+bytes||x.base+x.size<=base)continue;
            const auto* other=records.find(x.owner);
            if(!other||other->bus!=Pci||x.slot>=other->barCount||x.base>UINT32_MAX)continue;
            const auto bar=other->bars[x.slot];if((bar&7)||!bar||(bar&~15u)!=x.base)continue;
            const auto c=uint16_t(pciRead(other->bdf,4));
            // QEMU standard VGA has no DMA engine, even if firmware set BME.
            if((c&4)&&other->pciId!=0x11111234)continue;
            pciCommand(other->bdf,uint16_t(c&~6u));
            if(pciRead(other->bdf,4)&6){pciCommand(other->bdf,c);continue;}
            const unsigned off=16+4*x.slot;
            pciWrite(other->bdf,off,UINT32_MAX);const auto m=pciRead(other->bdf,off);pciWrite(other->bdf,off,bar);
            const auto size=~(m&~15u)+1;const bool restored=pciRead(other->bdf,off)==bar;
            pciCommand(other->bdf,c);
            if(restored&&(m&15)==(bar&15)&&size&&!(size&(size-1))&&!(x.base&(size-1))&&size<=x.size)
                resources.refine({x.owner,Mmio,Firmware,x.slot,x.base,size});
        }
        logNumber(nv?"NVME BAR base=":"AHCI BAR base=",base);logNumber(" bytes=",bytes);serial("\r\n");
        if(!valid||!resources.refine({r.id,Mmio,Firmware,slot,base,bytes})||!resources.usable(r.id,Mmio,slot)){
            pciCommand(r.bdf,uint16_t(cmd&~6u));writePort(0xcf8,saved);serial(nv?"NVME BAR RESOURCE REJECTED\r\n":"AHCI BAR RESOURCE REJECTED\r\n");
            for(unsigned j=0;j<resources.catalog().count;++j){resource::Record x{};if(resources.read(j,x)&&x.kind==Mmio){logNumber("MMIO owner=",x.owner);logNumber(" slot=",x.slot);logNumber(" base=",uint32_t(x.base));logNumber(" size=",uint32_t(x.size));logNumber(" flags=",x.flags);serial("\r\n");}} continue;
        }
        // Only map the register aperture, not an arbitrary firmware BAR.
        uint32_t mapped=bytes>=8192?8192:4096;
        bool ok=true;
        // NVMe doorbell stride is controller-specific. Map register page first
        // with MMIO decode enabled, then only the two queue-pair doorbells.
        if(nv){
            ok=vm::mapMmio(base,4096);
            if(ok){pciCommand(r.bdf,uint16_t((cmd&~4u)|2u|0x400u));ok=(pciRead(r.bdf,4)&6)==2;}
            if(ok){
                const auto high=reinterpret_cast<volatile uint32_t*>(base)[1];
                const uint32_t need=0x1000+3*(4u<<(high&15))+4;
                mapped=(need+4095)&~4095u;ok=mapped<=bytes;
            }
            if(ok)for(unsigned off=4096;off<mapped;off+=4096)if(!vm::mapMmio(base+off,4096)){ok=false;break;}
        }else for(unsigned off=0;off<mapped;off+=4096)if(!vm::mapMmio(base+off,4096)){ok=false;break;}
        if(ok&&!nv){pciCommand(r.bdf,uint16_t(cmd|6u|0x400u));ok=(pciRead(r.bdf,4)&6)==6;}
        writePort(0xcf8,saved);
        if(!ok){disableBootStorage(r.id);continue;}
        const bool loaded=nv?nvme::start(r.id,base,mapped,bootStorageDma,enableNvmeDma):ahci::start(r.id,base,mapped,bootStorageDma);
        auto* rec=records.find(r.id);rec->driver=uint32_t(nv?module::Id::BootNvme:module::Id::BootAhci);rec->state=loaded?Ready:DriverFailed;
        rec->flags|=Polled|PciMemoryDecode;
        if(!loaded)disableBootStorage(r.id);
        serial(nv?(loaded?"NVME CONTROLLER READY\r\n":"NVME CONTROLLER FAILED\r\n"):(loaded?"AHCI CONTROLLER READY\r\n":"AHCI CONTROLLER FAILED\r\n"));
    }
}
void discoverDevices(){
    usbHosts.init(alloc,free);reserveLegacy();
    auto cpu=legacy(BootCpu,Processor,device::Platform,Ready);auto smp=smpInfo();cpu.capacityLow=smp.detected;cpu.capacityHigh=smp.online;cpu.auxPort=smp.bspId;add(cpu);
    if(apicActive()){const auto& topology=firmwareApic();for(unsigned id=0;id<256;++id)if(topology.cpuPresent[id]&&id!=smp.bspId){auto ap=legacy(ApCpuBase+id,Processor,device::Platform,smpOnline(id)?Ready:Offline);ap.auxPort=id;add(ap);}}
    auto ram=legacy(ManagedMemory,Memory,device::Platform,Ready,0,NoIrq,0,0,CapacityKiB);
    MemoryStats stats{};appMemory.stats(&stats);ram.capacityLow=stats.totalKiB;add(ram);
    add(legacy(Pic,InterruptController,Legacy,apicActive()?Offline:Ready,0,NoIrq,0x20,0xa0,Interface));
    if(apicActive()){auto lapic=legacy(LocalApic,InterruptController,device::Platform,Ready,0,NoIrq,0,0,Interface);lapic.mmioLow=apicLocalAddress();lapic.capacityLow=apicCpuCount();lapic.capacityHigh=apicBspId();add(lapic);
        for(unsigned i=0;i<apicIoCount();++i){uint32_t a,g,p;if(!apicIoInfo(i,a,g,p))continue;auto io=legacy(IoApicBase+i,InterruptController,device::Platform,Ready,0,NoIrq,0,0,Interface);io.mmioLow=a;io.capacityLow=g;io.capacityHigh=p;add(io);}}
    add(legacy(Pit,Timer,Legacy,Ready,0,0,0x40,0x43,Interface));
    if(firmwareHpet()){
        auto hpet=legacy(Hpet,Timer,device::Platform,hpetActive()?Ready:Offline,0,NoIrq,0,0,Polled|Interface);
        hpet.mmioLow=firmwareHpet();add(hpet);
    }
    add(legacy(Vga,device::Display,Legacy,Detected,0,NoIrq,0x3c0,0x3d4,Interface));
    add(legacy(Ps2Keyboard,Keyboard,Legacy,Detected,0,1,0x60,0x64,Interface));
    add(legacy(Speaker,Audio,Legacy,Detected,0,NoIrq,0x42,0x61,Interface));
    // Config mechanism #1 probe only touches the address latch, restored
    // afterward. No configuration data register is ever written here.
    const auto previous=readPort(0xcf8);
    writePort(0xcf8,0x80000000);
    pciAvailable=readPort(0xcf8)==0x80000000;
    if(pciAvailable)scanPci(pciRead,[](const Record& r){
        plugAndPlay.noteBus(r.bdf>>8);plugAndPlay.noteBridge(r,pciRead);observePci(r);describeUsb(r);return add(r);
    });
    writePort(0xcf8,previous);
    discoverBootStorage();
    logNumber("RESOURCE INVENTORY count=",resources.catalog().count);serial("\r\n");
}
uint32_t matchDriver(const driver::Spec& spec){
    if(spec.flags&driver::BootBuiltin){uint32_t best=0;for(unsigned i=0;i<records.catalog().count;++i){
        const auto* r=records.at(i);if(r&&driver::matches(spec,*r)&&(spec.id==module::Id::BootNvme?nvme::ready(r->id):ahci::ready(r->id))&&(!best||r->id<best))best=r->id;
    }if(best)return best;}
    return driver::select(spec,records.catalog().count,[](unsigned i,Record& out){
        const auto* r=records.at(i);if(!r)return false;out=*r;return true;
    });
}
void reportDriver(const driver::Record& d,bool mouse){
    auto* r=records.find(d.deviceId);if(!r)return;
    r->driver=d.id;
    r->state=d.state==driver::Loaded?Ready:d.state==driver::NoDevice?Detected:
        d.state==driver::Disabled?DriverDisabled:d.state==driver::MissingImage?DriverMissing:
        d.state==driver::PendingResources?ResourcesPending:DriverFailed;
    if(d.state==driver::Loaded&&(d.flags&driver::Polling))r->flags|=Polled;
    const auto& spec=driver::specs[driver::index(module::Id(d.id))];
    if(d.state==driver::Loaded&&spec.secondary==Ps2Mouse&&mouse)
        add(legacy(Ps2Mouse,Mouse,Legacy,Ready,d.id,12,0x60,0x64,Interface));
    if(d.state==driver::Loaded&&usbHosts.bound(d.deviceId)){
        attachRootProbe(d.deviceId,usb_pci_type(r->pciClass));
        serial(usb_controller_name(usb_pci_type(r->pciClass)));serial(" HCD BOUND\r\n");
    }
    if(live)plugAndPlay.publish();
}
void reportMountedDevices(){
    add(legacy(PrimaryIde,StorageController,Legacy,Ready,0,NoIrq,0x1f0,0x3f6,Interface|Polled));
    for(unsigned i=0;i<2;++i){
        BlockInfo info{};
        if(!ide_info(i,&info)||!info.sectors)continue;
        auto disk=legacy(AtaMaster+i,Disk,Ata,info.ready?Ready:Offline,0,NoIrq,0x1f0,0x3f6,Polled|CapacitySectors);
        disk.capacityLow=uint32_t(info.sectors);disk.capacityHigh=uint32_t(info.sectors>>32);add(disk);
    }
    for(unsigned i=0;i<ahci::count();++i){
        uint32_t owner;unsigned port;if(!ahci::identity(i,owner,port))continue;
        auto* d=ahci::device(i);auto disk=legacy(0x10000000u|((owner-device::PciIdBase)<<5)|port,Disk,Sata,
            d->status(d->context)?Offline:Ready,uint32_t(module::Id::BootAhci),NoIrq,port,0,Polled|CapacitySectors);
        disk.bdf=owner;disk.capacityLow=uint32_t(d->sectors);disk.capacityHigh=uint32_t(d->sectors>>32);add(disk);
    }
    for(unsigned i=0;i<nvme::count();++i){
        uint32_t owner,nsid;if(!nvme::identity(i,owner,nsid))continue;
        auto* d=nvme::device(i);auto disk=legacy(0x20000000u+i,Disk,Nvme,
            d->status(d->context)&BLOCK_OFFLINE?Offline:Ready,uint32_t(module::Id::BootNvme),NoIrq,nsid,0,Polled|CapacitySectors);
        disk.bdf=owner;disk.capacityLow=uint32_t(d->sectors);disk.capacityHigh=uint32_t(d->sectors>>32);add(disk);
    }
    logNumber("DEVICE INVENTORY count=",records.catalog().count);serial("\r\n");
    if(records.catalog().flags&Incomplete)serial("DEVICE INVENTORY INCOMPLETE\r\n");
    if(pciAvailable){plugAndPlay.start(hal::ticks());live=true;serial("PNP READY PCI\r\n");}
}
bool driverResources(const driver::Spec& spec,uint32_t id){
    if(!(spec.flags&driver::PciMatch))return true;
    auto* r=records.find(id);if(!r||!driver::matches(spec,*r))return false;
    if(spec.kind==Usb){
        if(spec.id==module::Id::Uhci&&!(r->flags&PciIoDecode)&&r->barCount>4&&r->bars[4]==1)assignPciIo(*r,4,32);
        if((spec.id==module::Id::Ohci||spec.id==module::Id::Ehci||spec.id==module::Id::Xhci)&&!usbResources(*r))prepareUsbMmio(*r);
        return usbResources(*r);
    }if(spec.id==module::Id::Network){
        if(!(r->flags&PciIoDecode)&&!resumeNetworkIo(*r))assignPciIo(*r,0,256);
        return !(records.catalog().flags&Incomplete)&&(r->flags&PciIoDecode)&&r->barCount&&
            (r->bars[0]&255)==1&&r->bars[0]>=0x1001&&r->bars[0]<=0xff01&&
            resources.usable(id,resource::Io,0);
    }
    return false;
}
int pollUsbInput(Pointer* p){return usbHidInput.poll(p);}
bool usbInputReady(){return usbHidInput.ready();}
bool usbMousePresent(){return usbHidInput.mouse();}
unsigned usbPointerFlags(){return usbHidInput.flags();}
void pollPlugAndPlay(uint32_t ticks,bool allowStart){
    if(!live)return;
#ifdef OS_USB_TRANSFER_DIAGNOSTICS
    for(auto* n=rootProbes;n;n=n->next)n->probe.poll(ticks);
#else
    if(usbDiskIo)return;
    for(auto* n=rootProbes;n;n=n->next)n->probe.poll(ticks,allowStart);
    if(!allowStart)return;
#endif
    if(!plugAndPlay.dueNow(ticks))return;
    const auto previous=readPort(0xcf8);
    const bool scanned=plugAndPlay.tick(ticks,records,pciRead,alloc,free,[](pnp::Event e,const Record& r){
        if(e!=pnp::Arrival){
            // Boot storage cannot be dynamically rebound. Revoke access and retain DMA on an unexpected PCI change.
            if(ahci::quarantine(r.id)||nvme::quarantine(r.id)){
                if(e==pnp::Change)disableBootStorage(r.id);
                resources.markIncomplete();serial("BOOT STORAGE PCI CHANGE QUARANTINED\r\n");return;
            }
            if(suspendedNetwork==r.id)suspendedNetwork=suspendedBar=0;
            // A changed BAR is no longer safe to touch. Disabling bus
            // mastering on the same present function precedes revocation.
            if(r.kind==Usb&&usbHosts.owns(r.id)){
                const bool present=pciRead(r.bdf,0)==r.pciId;
                if(present){const uint16_t command=uint16_t(pciRead(r.bdf,4));pciCommand(r.bdf,uint16_t(command&~4u));
                    if(pciRead(r.bdf,4)&4){usbHosts.quarantine(r.id);resources.markIncomplete();serial("USB DMA STOP FAILED\r\n");return;}}
                if(usbHosts.detachId(r.id,false)!=USB_OK){resources.markIncomplete();serial("USB HCD STOP FAILED\r\n");return;}
                detachRootProbe(r.id);
            }
            disconnectDriver(r.id);
            resources.remove(r.id);
            if(e==pnp::Change)if(auto* current=records.find(r.id)){
                current->driver=0;current->state=Detected;current->flags&=~Polled;
                observePci(*current);describeUsb(*current);
            }
        }else {observePci(r);describeUsb(r);}
        serial(e==pnp::Arrival?"PNP ARRIVAL":e==pnp::Removal?"PNP REMOVAL":"PNP CHANGE");
        logNumber(" id=",r.id);logNumber(" pci=",r.pciId);serial("\r\n");
    });
    if(scanned){
        suspendConflictedNetwork();
        // A new PCI claim can conflict with an already bound USB aperture.
        // Revoke I/O and DMA before any HCD callback touches the old BAR.
        for(uint32_t i=0;i<records.catalog().count;++i){
            auto* r=records.find(records.at(i)->id);
            if(r->kind!=Usb||!usbHosts.owns(r->id)||usbResources(*r))continue;
            if(pciRead(r->bdf,0)==r->pciId){
                pciCommand(r->bdf,uint16_t(pciRead(r->bdf,4)&~7u));
                if(pciRead(r->bdf,4)&7){usbHosts.quarantine(r->id);resources.markIncomplete();continue;}
            }
            if(usbHosts.detachId(r->id,false)!=USB_OK){resources.markIncomplete();continue;}
            detachRootProbe(r->id);
            resources.remove(r->id,resource::DmaBuffer);disconnectDriver(r->id);
            r->flags&=~(PciIoDecode|PciMemoryDecode|Polled);r->state=ResourcesPending;
            plugAndPlay.publish();serial("USB HCD RESOURCE CONFLICT\r\n");
        }
    }
    writePort(0xcf8,previous);
    if(scanned)reconcileDrivers(allowStart);
}
pnp::Status pnpStatus(){return plugAndPlay.status((records.catalog().flags&Incomplete)!=0);}
device::Catalog deviceCatalog(){return records.catalog();}
bool deviceRecord(uint32_t index,device::Record& out){
    const auto* r=records.at(index);if(!r)return false;out=*r;
    // Read only the existing block layer's state, no IDENTIFY/read/write.
    if(out.bus==Ata && out.id>=AtaMaster && out.id<=AtaSlave){
        BlockInfo info{};if(!ide_info(out.id-AtaMaster,&info)||!info.ready)out.state=Offline;
    }
    return true;
}
resource::Catalog resourceCatalog(){return resources.catalog();}
bool resourceRecord(uint32_t index,resource::Record& out){
    if(!resources.read(index,out))return false;
    // Resident-driver physical addresses are kernel-private.
    if(out.kind==resource::DmaBuffer)out.base=0;
    return true;
}
int mapOwnedMmio(uint32_t id,uint32_t base,uint32_t bytes){
    if(!bytes||(base&4095)||(bytes&4095)||uint64_t(base)+bytes>0x100000000ull||
       !resources.usable(id,resource::Mmio,0))return 0;
    for(uint32_t i=0;i<resources.catalog().count;++i){resource::Record r{};
        if(resources.read(i,r)&&r.owner==id&&r.kind==resource::Mmio&&r.slot==0&&
           base>=r.base&&uint64_t(base)+bytes<=r.base+r.size){
            for(uint32_t n=0;n<bytes;n+=4096)if(!vm::mapMmio(base+n,4096))return 0;
            return 1;
        }
    }
    return 0;
}
bool claimDma(module::Id module,uint32_t id,uint32_t base,uint32_t bytes){
    if(!residentContains(module,base,bytes)||!records.find(id))return false;
    if(!resources.claim({id,resource::DmaBuffer,resource::Assigned,0,base,bytes},alloc,free))return false;
    logNumber("RESOURCE DMA CLAIM id=",id);logNumber(" bytes=",bytes);serial("\r\n");
    return true;
}
void releaseDma(uint32_t id){resources.remove(id,resource::DmaBuffer);}
bool usbBound(uint32_t id){return usbHosts.bound(id);}
bool usbDetach(uint32_t id){
#ifndef OS_USB_TRANSFER_DIAGNOSTICS
    if(usbDiskIo)return false;
#endif
    const auto rc=usbHosts.detachId(id,true);
    if(rc==USB_OK||rc==USB_NO_DEVICE){detachRootProbe(id);return true;}return false;
}
const UsbHostApi usbHostApi{
    OS_USB_HOST_ABI,sizeof(UsbHostApi),
    [](uint32_t id,const UsbHostCaps* caps,const UsbHcdOps* ops,void* ctx,uint32_t* out)->uint32_t{
        if(!caps||!ops||!out)return USB_INVALID;*out=0;
        const auto* r=records.find(id);if(!r||r->kind!=Usb)return USB_NO_DEVICE;
        if(!usbResources(*r))return USB_BUSY;
        return usbHosts.bind(id,usb_pci_type(r->pciClass),*caps,*ops,ctx,*out);
    },
    [](uint32_t h){const auto id=usbHosts.idForHandle(h);const auto rc=usbHosts.unbind(h);if(rc==USB_OK)releaseDma(id);return rc;},
    [](uint32_t h,uint32_t p,UsbPortStatus* out)->uint32_t{return out?usbHosts.portStatus(h,p,*out):USB_INVALID;},
    [](uint32_t h,uint32_t p,uint32_t c){return usbHosts.portCommand(h,p,c);},
    [](uint32_t h,const UsbDeviceConfig* c,uint32_t* out)->uint32_t{return c&&out?usbHosts.openDevice(h,*c,*out):USB_INVALID;},
    [](uint32_t h){return usbHosts.addressDevice(h);},
    [](uint32_t h){return usbHosts.closeDevice(h);},
    [](uint32_t h,const UsbEndpointConfig* c,uint32_t* out)->uint32_t{return c&&out?usbHosts.openEndpoint(h,*c,*out):USB_INVALID;},
    [](uint32_t h){return usbHosts.closeEndpoint(h);},
    [](uint32_t h){return usbHosts.resetEndpoint(h);},
    [](uint32_t h,const UsbTransfer* t,uint32_t* out)->uint32_t{return t&&out?usbHosts.submit(h,*t,*out):USB_INVALID;},
    [](uint32_t ticket){return usbHosts.cancel(ticket);},
    [](uint32_t ticket,UsbCompletion* out)->uint32_t{return out?usbHosts.result(ticket,*out):USB_INVALID;},
    [](uint32_t d,uint32_t n,uint32_t t,uint32_t m){return usbHosts.configureHub(d,n,t,m);}
};
bool releaseDevices(){
    live=false;plugAndPlay.stop();
    const bool sataStopped=ahci::stopAll(disableBootStorage),nvmeStopped=nvme::stopAll(disableBootStorage);
    if(!sataStopped||!nvmeStopped)return false;
    if(usbHidInput.dropped)serial("USB HID INPUT queue overflow or data loss\r\n");
    if(!usbHosts.clear()){serial("USB HCD SHUTDOWN FAILED\r\n");return false;}
    while(rootProbes){auto* n=rootProbes;rootProbes=n->next;n->probe.detached();free(n);} resources.clear(free);records.clear(free);return true;
}
}
