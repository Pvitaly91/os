#include "power_runtime.hpp"
#include "core/acpi.hpp"
#include "core/memory.hpp"
#include "machine.h"
#include "io.h"
#include "core/hal_clock.h"
#include "physical.hpp"
#include "boot_info.hpp"

namespace os::x86 {
namespace {
acpi::Config config;
uint32_t mode=power::PowerOff;
const uint8_t* firmware(uint32_t a,uint32_t n){
    if(a>=0x80000&&a<0xa0000&&n<=0xa0000-a)return reinterpret_cast<const uint8_t*>(a);
    if(a>=0xe0000&&a<0x100000&&n<=0x100000-a)return reinterpret_cast<const uint8_t*>(a);
    const auto& m=bootMap();
    if(m.signature!=0x534d4150||m.count>memory::MaxRanges)return nullptr;
    for(unsigned i=0;i<m.count;++i){const auto& e=m.entries[i];
        if((e.type==2||e.type==3||e.type==4)&&a>=e.base&&uint64_t(a)-e.base<=e.length&&n<=e.length-(uint64_t(a)-e.base))
            return reinterpret_cast<const uint8_t*>(a);
    }return nullptr;
}
uint32_t read(acpi::Register r){
    if(r.space==1){if(r.bytes==1)return in8(uint16_t(r.address));if(r.bytes==2)return in16(uint16_t(r.address));
        uint32_t v;uint16_t port=uint16_t(r.address);__asm {mov dx,port
            in eax,dx
            mov v,eax}return v;}
    if(r.bytes==1)return *reinterpret_cast<volatile uint8_t*>(r.address);
    if(r.bytes==2)return *reinterpret_cast<volatile uint16_t*>(r.address);
    return *reinterpret_cast<volatile uint32_t*>(r.address);
}
void write(acpi::Register r,uint32_t v){
    if(r.space==1){if(r.bytes==1)out8(uint16_t(r.address),uint8_t(v));else if(r.bytes==2)out16(uint16_t(r.address),uint16_t(v));
        else{uint16_t port=uint16_t(r.address);__asm {mov dx,port
            mov eax,v
            out dx,eax}}return;}
    if(r.bytes==1)*reinterpret_cast<volatile uint8_t*>(r.address)=uint8_t(v);
    else if(r.bytes==2)*reinterpret_cast<volatile uint16_t*>(r.address)=uint16_t(v);
    else *reinterpret_cast<volatile uint32_t*>(r.address)=v;
}
}
void initPower(){
    const auto* info=bootInfo();
    const unsigned ebda=info?0:unsigned(*reinterpret_cast<volatile uint16_t*>(0x40e))<<4;
    config=acpi::discover({firmware},ebda,info?info->rsdp:0);
    if(config.legacyReset)config.status.flags|=power::LegacyReset;
    logNumber("ACPI flags=",config.status.flags);logNumber(" revision=",config.status.revision);
    logNumber(" sleep=",config.status.sleepMask);logNumber(" batteries=",config.status.batteries);serial("\r\n");
}
uint32_t firmwareHpet(){return config.hpetAddress;}
const apic::Topology& firmwareApic(){return config.interrupts;}
power::Status powerStatus(){return config.status;}
bool setPowerMode(uint32_t m){
    if(m==power::PowerOff&&!(config.status.flags&power::Shutdown))return false;
    if(m==power::Restart&&!(config.status.flags&(power::Reset|power::LegacyReset)))return false;
    if(m!=power::PowerOff&&m!=power::Restart)return false;mode=m;return true;
}
void cancelPowerMode(){mode=power::PowerOff;}
uint32_t powerMode(){return mode;}
void finishPower(){
    if(mode==power::Restart){
        if(config.reset){serial("ACPI RESET\r\n");write(config.reset,config.resetValue);
            const uint32_t start=hal_clock_now();for(unsigned i=0;i<10000000u&&uint32_t(hal_clock_now()-start)<10000000u;++i){}}
        if(config.legacyReset){serial("POWER legacy 8042 reset\r\n");for(unsigned i=0;i<1000000;++i)if(!(in8(0x64)&2)){out8(0x64,0xfe);break;}}
        serial("POWER reset unavailable; halted\r\n");return;
    }
    if(!(config.status.flags&power::Shutdown)){serial("POWER ACPI S5 unavailable; halted\r\n");return;}
    if(config.status.flags&power::ReducedHardware){
        if(config.sleepStatus&&config.sleepStatus.bytes==1)write(config.sleepStatus,0x80);
        serial("ACPI S5 reduced hardware\r\n");write(config.sleepControl,(config.s5a<<2)|0x20);
    }else {
        auto a=config.pm1a,b=config.pm1b;
        if(!(read(a)&1)&&config.smi&&config.enable){
            out8(uint16_t(config.smi),config.enable);
            const auto start=hal_clock_now();for(unsigned i=0;i<10000000u&&!(read(a)&1)&&uint32_t(hal_clock_now()-start)<300000000u;++i){}
        }
        if(!(read(a)&1)){serial("POWER ACPI enable failed; halted\r\n");return;}
        const auto av=acpi::sleepValue(read(a),config.s5a,false),bv=b?acpi::sleepValue(read(b),config.s5b,false):0;
        write(a,av);if(b)write(b,bv);
        serial("ACPI S5\r\n");write(a,av|0x2000);if(b)write(b,bv|0x2000);
    }
    const uint32_t start=hal_clock_now();for(unsigned i=0;i<10000000u&&uint32_t(hal_clock_now()-start)<100000000u;++i){}
    serial("POWER S5 returned; halted\r\n");
}
}

