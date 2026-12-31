#include "apic_runtime.hpp"
#include "power_runtime.hpp"
#include "virtual.hpp"
#include "physical.hpp"
#include "machine.h"
namespace os::x86 {
namespace {
struct Io {
    volatile uint32_t* regs;
    apic::Range range;
    uint32_t low[120],high[120];
};
Io chips[apic::MaxIo]{};
apic::Route routes[apic::IsaLines]{};
IrqHandler handlers[apic::IsaLines]{};
volatile uint32_t* lapic=nullptr;
uint32_t oldMsr,oldSvr,oldTpr,bspId,oldLvt[7];
unsigned chipCount,lvtCount,cpuCount;
bool active=false,msrChanged=false;
constexpr unsigned lvtRegs[]={0x320,0x350,0x360,0x370,0x340,0x330,0x2f0};
bool supported(){
    uint32_t changed;
    __asm {
        pushfd
        pop eax
        mov ecx,eax
        xor eax,00200000h
        push eax
        popfd
        pushfd
        pop eax
        xor eax,ecx
        and eax,00200000h
        mov changed,eax
        push ecx
        popfd
    }
    if(!changed)return false;
    uint32_t maxLeaf,features;
    __asm {xor eax,eax
           cpuid
           mov maxLeaf,eax}
    if(!maxLeaf)return false;
    __asm {mov eax,1
           cpuid
           mov features,edx}
    return (features&((1u<<9)|(1u<<5)))==((1u<<9)|(1u<<5));
}
void readBase(uint32_t& low,uint32_t& high){
    uint32_t a,b;
    __asm {mov ecx,01bh
           rdmsr
           mov a,eax
           mov b,edx}
    low=a;high=b;
}
void writeBase(uint32_t value){
    __asm {mov ecx,01bh
           mov eax,value
           xor edx,edx
           wrmsr}
}
uint32_t readIo(Io& io,unsigned reg){io.regs[0]=reg;return io.regs[4];}
void writeIo(Io& io,unsigned reg,uint32_t v){io.regs[0]=reg;io.regs[4]=v;}
void setRoute(unsigned irq,bool masked){
    const auto& r=routes[irq];auto& io=chips[r.io];const unsigned reg=0x10+2*r.pin;
    // With IF clear, mask before changing physical destination. Do not
    // reuse delivery status or remote-IRR (read-only) bits as configuration.
    writeIo(io,reg,r.low|apic::Mask);
    writeIo(io,reg+1,bspId<<24);
    writeIo(io,reg,masked?r.low:r.low&~apic::Mask);
}
void maskAll(){
    for(unsigned i=0;i<chipCount;++i)for(unsigned j=0;j<chips[i].range.count;++j){
        auto& io=chips[i];const unsigned reg=0x10+2*j;
        writeIo(io,reg,readIo(io,reg)|apic::Mask);
    }
}
void maskLocal(){
    for(unsigned i=0;i<lvtCount;++i)lapic[lvtRegs[i]/4]=lapic[lvtRegs[i]/4]|apic::Mask;
}
}
bool startApic(){
    const auto& t=firmwareApic();
    if(!t.valid){serial("APIC unavailable: MADT absent or unsupported\r\n");return false;}
    if(!supported()){serial("APIC unavailable: CPU feature absent\r\n");return false;}
    uint32_t high;readBase(oldMsr,high);
    // The current HAL supports xAPIC MMIO only; do not change x2APIC mode or
    // relocate firmware's APIC. BSP bit and physical address must agree.
    if(high||(oldMsr&0x400)||!(oldMsr&0x100)||(oldMsr&0xfffff000u)!=t.localAddress){
        serial("APIC unavailable: unsupported APIC_BASE\r\n");return false;
    }
    if(!vm::mapMmio(t.localAddress,4096))return false;
    lapic=reinterpret_cast<volatile uint32_t*>(t.localAddress);
    // Inspect IOAPIC register apertures and validate all ranges/routes before
    // applying any changes. IOREGSEL is eight bits (max 120 redirections).
    apic::Range ranges[apic::MaxIo]{};
    for(unsigned i=0;i<t.ioCount;++i){
        if(!vm::mapMmio(t.io[i].address,4096))return false;
        auto& io=chips[i];io.regs=reinterpret_cast<volatile uint32_t*>(t.io[i].address);
        const uint32_t id=readIo(io,0),version=readIo(io,1);
        const unsigned pins=((version>>16)&255)+1;
        if(version==UINT32_MAX||!(version&255)||pins>120||(id>>24)!=t.io[i].id){
            serial("APIC unavailable: IOAPIC identity/range\r\n");return false;
        }
        ranges[i]=io.range={t.io[i].gsi,pins};
    }
    if(!apic::routes(t,ranges,routes)){serial("APIC unavailable: invalid GSI routes\r\n");return false;}
    if(!(oldMsr&0x800)){writeBase(oldMsr|0x800);msrChanged=true;}
    const auto version=lapic[0x30/4];bspId=lapic[0x20/4]>>24;
    lvtCount=((version>>16)&255)+1;
    if(version==UINT32_MAX||(version&255)<0x10||lvtCount<4||!t.cpuPresent[bspId]){
        if(msrChanged){writeBase(oldMsr);msrChanged=false;}
        serial("APIC unavailable: LAPIC identity/version\r\n");return false;
    }
    if(lvtCount>7)lvtCount=7;
    chipCount=t.ioCount;cpuCount=t.cpuCount;
    oldSvr=lapic[0xf0/4];oldTpr=lapic[0x80/4];
    for(unsigned i=0;i<lvtCount;++i)oldLvt[i]=lapic[lvtRegs[i]/4];
    for(unsigned i=0;i<chipCount;++i)for(unsigned j=0;j<chips[i].range.count;++j){
        auto& io=chips[i];const unsigned reg=0x10+2*j;io.low[j]=readIo(io,reg);io.high[j]=readIo(io,reg+1);
    }
    maskAll();maskLocal();
    lapic[0x80/4]=0; // allow all fixed-priority vectors
    lapic[0x370/4]=apic::Mask|apic::ErrorVector;
    lapic[0x280/4]=0;(void)lapic[0x280/4];
    // Physical fixed delivery. Preserve NMI routing explicitly described by MADT.
    for(unsigned lint=0;lint<2;++lint){
        const auto specific=t.nmi[t.cpuUid[bspId]][lint],common=t.allNmi[lint];
        const auto f=specific?specific:common;
        lapic[(0x350+lint*0x10)/4]=f?(4u<<8)|apic::electrical(f):apic::Mask;
    }
    // Software enable, spurious vector FF. EOI broadcast suppression stays off.
    lapic[0xf0/4]=0x100|apic::SpuriousVector;
    for(unsigned irq=0;irq<apic::IsaLines;++irq)if(routes[irq].valid)setRoute(irq,true);
    active=true;
    logNumber("APIC READY bsp=",bspId);logNumber(" cpus=",cpuCount);logNumber(" ioapics=",chipCount);serial("\r\n");
    for(unsigned i=0;i<chipCount;++i){logNumber("IOAPIC id=",t.io[i].id);logNumber(" gsi=",chips[i].range.first);logNumber(" pins=",chips[i].range.count);serial("\r\n");}
    for(unsigned irq=0;irq<apic::IsaLines;++irq)if(routes[irq].valid){
        logNumber("IOAPIC ROUTE irq=",irq);logNumber(" gsi=",routes[irq].gsi);logNumber(" level=",!!(routes[irq].low&(1u<<15)));logNumber(" low=",!!(routes[irq].low&(1u<<13)));serial("\r\n");
    }
    return true;
}
bool apicActive(){return active;}
bool apicClock(){if(!active||!routes[0].valid)return false;setRoute(0,false);return true;}
bool apicAttach(unsigned line,IrqHandler h){
    if(!active||!line||line==2||line>=apic::IsaLines||!routes[line].valid||!h||handlers[line])return false;
    handlers[line]=h;setRoute(line,false);return true;
}
bool apicDetach(unsigned line,IrqHandler h){
    if(!active||line>=apic::IsaLines||!h||handlers[line]!=h)return false;
    setRoute(line,true);handlers[line]=nullptr;return true;
}
bool apicDispatch(unsigned line,volatile InterruptStats& s){
    if(line>=apic::IsaLines)return false;
    const unsigned v=apic::FirstVector+line;
    if(!(lapic[(0x100+(v/32)*0x10)/4]&(1u<<(v%32)))){++s.spurious;return false;}
    if(!line)++s.ticks;
    else if(handlers[line]){
        if(line==1)++s.keyboard;if(line==12)++s.mouse;
        handlers[line]();
    }else {++s.unhandled;if(routes[line].valid)setRoute(line,true);}
    lapic[0xb0/4]=0; // Local APIC EOI also completes level-triggered IOAPIC delivery
    return line==0;
}
void apicError(volatile InterruptStats& s){
    ++s.unhandled;lapic[0x280/4]=0;(void)lapic[0x280/4];lapic[0xb0/4]=0;
}
void stopApic(bool rollback){
    if(!active)return;
    maskAll();maskLocal();
    if(rollback){
        for(unsigned i=0;i<chipCount;++i)for(unsigned j=0;j<chips[i].range.count;++j){
            auto& io=chips[i];const unsigned reg=0x10+2*j;
            writeIo(io,reg+1,io.high[j]);writeIo(io,reg,io.low[j]);
        }
        lapic[0xf0/4]=oldSvr;lapic[0x80/4]=oldTpr;
        for(unsigned i=0;i<lvtCount;++i)lapic[lvtRegs[i]/4]=oldLvt[i];
        if(msrChanged)writeBase(oldMsr);
    }else lapic[0xf0/4]=apic::SpuriousVector;
    active=false;msrChanged=false;
}
uint32_t apicLocalAddress(){return active?reinterpret_cast<uint32_t>(lapic):0;}
unsigned apicIoCount(){return active?chipCount:0;}
bool apicIoInfo(unsigned i,uint32_t& a,uint32_t& g,uint32_t& pins){
    if(!active||i>=chipCount)return false;
    a=reinterpret_cast<uint32_t>(chips[i].regs);g=chips[i].range.first;pins=chips[i].range.count;return true;
}
unsigned apicCpuCount(){return active?cpuCount:1;}
unsigned apicBspId(){return active?bspId:0;}
}
