#pragma once
#include <stdint.h>

// Read-only, pointer-free device inventory ABI. IDs are stable for a boot
// topology: legacy interfaces use explicit IDs, PCI functions use 0x10000|BDF.
// No register access, kernel addresses, callbacks or BAR sizing across Ring 3.
namespace os::device {
enum Kind : uint32_t { Processor=1, Memory, Display, Keyboard, Mouse, Disk,
    StorageController, Network, Audio, Usb, Bridge, Timer, InterruptController,
    System, Other };
enum Bus : uint32_t { Platform=1, Legacy, Pci, Ata, UsbBus, Sata, Nvme };
enum State : uint32_t { Detected=1, Ready, DriverMissing, DriverFailed, Offline, DriverDisabled, ResourcesPending };
enum Flags : uint32_t { PciIrqHint=1, Polled=2, CapacityKiB=4, CapacitySectors=8,
    Interface=16, PciIoDecode=32, PciMemoryDecode=64 };
enum CatalogFlags : uint32_t { Incomplete=1 };
enum LegacyId : uint32_t { BootCpu=1, ManagedMemory, Pic, Pit, Hpet, Vga,
    Ps2Keyboard, Ps2Mouse, Speaker, PrimaryIde, AtaMaster, AtaSlave, LocalApic, IoApicBase=0x1000, ApCpuBase=0x2000 };
constexpr uint32_t NoIrq=0xffffffffu, PciIdBase=0x10000u, UsbIdBase=0x20000u;
// UsbBus: pciId=VID|PID<<16, pciClass=class/subclass/protocol in high 24 bits,
// bdf=parent inventory ID, port=upstream port, auxPort=speed, capacityLow=hub port count or capacity sectors (CapacitySectors).
struct Record {
    uint32_t id,kind,bus,state,driver,flags,irq,port,auxPort,mmioLow,mmioHigh;
    uint32_t capacityLow,capacityHigh,pciId,pciClass,bdf,barCount,bars[6];
};
struct Catalog { uint32_t count,flags; };
struct ReadRequest { uint32_t index,out; };
static_assert(sizeof(Record)==92 && sizeof(Catalog)==8 && sizeof(ReadRequest)==8,"device ABI");
constexpr uint32_t bdf(unsigned bus,unsigned slot,unsigned fn){return (bus<<8)|(slot<<3)|fn;}
constexpr Kind pciKind(uint32_t code){
    const auto cls=code>>24,sub=(code>>16)&255;
    switch(cls){
    case 1:return StorageController;
    case 2:return Network;
    case 3:return Display;
    case 4:return sub==1||sub==3?Audio:Other;
    case 5:return Memory;
    case 6:return Bridge;
    case 8:return System;
    case 9:return sub==0?Keyboard:sub==2?Mouse:Other;
    case 12:return sub==3?Usb:Other;
    default:return Other;
    }
}
// Conventional PCI config mechanism #1: enumerate functions on each bus,
// only read config registers (no command changes or BAR sizing).
template<class Read,class Report> bool scanPciSlot(unsigned bus,unsigned slot,Read read,Report report){
        const auto first=bdf(bus,slot,0);
        uint32_t id=read(first,0);
        if((id&65535)==65535 || !(id&65535))return true;
        const unsigned functions=(read(first,12)&0x00800000u)?8:1;
        for(unsigned fn=0;fn<functions;++fn){
            const auto location=bdf(bus,slot,fn);
            if(fn)id=read(location,0);
            if((id&65535)==65535 || !(id&65535))continue;
            Record r{};r.id=PciIdBase|location;r.bus=Pci;r.state=Detected;r.bdf=location;r.pciId=id;
            r.pciClass=read(location,8);r.kind=pciKind(r.pciClass);
            const auto command=read(location,4);if(command&1)r.flags|=PciIoDecode;if(command&2)r.flags|=PciMemoryDecode;
            const auto header=(read(location,12)>>16)&127;
            r.barCount=header==0?6:header==1?2:header==2?1:0;
            for(unsigned i=0;i<r.barCount;++i)r.bars[i]=read(location,16+4*i);
            r.irq=NoIrq;
            if(header<=2){
                const auto line=read(location,60);
                if((line&255)!=255 && ((line>>8)&255)>=1 && ((line>>8)&255)<=4){
                    r.irq=line&255;r.flags|=PciIrqHint;
                }
            }
            if(!report(r))return false;
        }
    return true;
}
template<class Read,class Report> bool scanPci(Read read,Report report){
    for(unsigned bus=0;bus<256;++bus)for(unsigned slot=0;slot<32;++slot)
        if(!scanPciSlot(bus,slot,read,report))return false;
    return true;
}
}
