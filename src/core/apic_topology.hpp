#pragma once
#include <stdint.h>
namespace os::apic {
// Firmware topology for xAPIC. No AP startup or x2APIC programming here.
// Overflow/malformed/ambiguous topology is rejected, not silently truncated.
constexpr unsigned MaxIo=16,IsaLines=16;
struct Io {uint32_t address,gsi;uint8_t id;};
struct Override {uint32_t gsi;uint8_t flags;bool present;};
struct Topology {
    uint32_t localAddress,flags;
    unsigned ioCount,cpuCount;
    Io io[MaxIo];
    uint8_t cpuUid[256],cpuPresent[256];
    uint8_t nmi[256][2],allNmi[2]; // high bit marks an explicit LINT assignment
    Override iso[IsaLines];
    bool valid;
};
inline uint32_t le(const uint8_t* p,unsigned n){
    uint32_t x=0;for(unsigned i=0;i<n;++i)x|=uint32_t(p[i])<<(8*i);return x;
}
inline bool mmio(uint32_t a){return a>=0x100000u&&!(a&4095);}
inline bool irqFlags(uint32_t f){return !(f&~15u)&&(f&3)!=2&&((f>>2)&3)!=2;}
inline uint32_t electrical(uint8_t flags){return ((flags&3)==3?1u<<13:0)|((flags&12)==12?1u<<15:0);}
inline bool parse(const uint8_t* p,uint32_t bytes,Topology& out){
    out={};
    if(!p||bytes<44||p[0]!='A'||p[1]!='P'||p[2]!='I'||p[3]!='C'||le(p+4,4)!=bytes)return false;
    uint8_t sum=0;for(uint32_t i=0;i<bytes;++i)sum=uint8_t(sum+p[i]);if(sum)return false;
    Topology t{};t.localAddress=le(p+36,4);t.flags=le(p+40,4);
    bool addressOverride=false;
    for(uint32_t i=44;i<bytes;){
        if(bytes-i<2)return false;
        const uint8_t* e=p+i;const unsigned n=e[1];
        if(n<2||n>bytes-i)return false;
        switch(e[0]){
        case 0: // processor Local APIC
            if(n!=8)return false;
            if(le(e+4,4)&1){
                if(t.cpuPresent[e[3]])return false;
                for(unsigned j=0;j<256;++j)if(t.cpuPresent[j]&&t.cpuUid[j]==e[2])return false;
                t.cpuPresent[e[3]]=1;t.cpuUid[e[3]]=e[2];++t.cpuCount;
            }break;
        case 1: // I/O APIC
            if(n!=12||t.ioCount==MaxIo||!mmio(le(e+4,4)))return false;
            for(unsigned j=0;j<t.ioCount;++j)if(t.io[j].id==e[2]||t.io[j].address==le(e+4,4)||t.io[j].gsi==le(e+8,4))return false;
            t.io[t.ioCount++]={le(e+4,4),le(e+8,4),e[2]};break;
        case 2: // ISA interrupt-source override (ACPI bus 0)
            if(n!=10||e[2]||e[3]>=IsaLines||!irqFlags(le(e+8,2))||t.iso[e[3]].present)return false;
            t.iso[e[3]]={le(e+4,4),e[8],true};break;
        case 3: // I/O APIC NMI source needs a dedicated NMI routing implementation
            return false;
        case 4:{
            if(n!=6||e[5]>1||!irqFlags(le(e+3,2)))return false;
            auto& f=e[2]==255?t.allNmi[e[5]]:t.nmi[e[2]][e[5]];
            if(f)return false;f=uint8_t(0x80|e[3]);break;
        }
        case 5: // 64-bit local address override: IA-32 mapping must fit below 4 GiB
            if(n!=12||addressOverride||le(e+8,4))return false;
            t.localAddress=le(e+4,4);addressOverride=true;break;
        case 9: // enabled x2APIC-only topology is outside this xAPIC backend
            if(n!=16||(le(e+8,4)&1))return false;break;
        case 10: return false; // x2APIC NMI topology
        default: break; // other architectures / future non-routing records
        }
        i+=n;
    }
    if(!mmio(t.localAddress)||!t.cpuCount||!t.ioCount)return false;
    for(unsigned i=0;i<t.ioCount;++i)if(t.io[i].address==t.localAddress)return false;
    t.valid=true;out=t;return true;
}
struct Range {uint32_t first,count;};
struct Route {uint32_t gsi,low;uint8_t io,pin;bool valid;};
constexpr unsigned FirstVector=0x20,SpuriousVector=0xff,ErrorVector=0xfe;
constexpr uint32_t Mask=1u<<16;
inline bool routes(const Topology& t,const Range* ranges,Route (&out)[IsaLines]){
    for(auto& r:out)r={};
    if(!t.valid||!ranges||!t.ioCount||t.ioCount>MaxIo)return false;
    for(unsigned i=0;i<t.ioCount;++i){
        auto a=ranges[i];if(a.first!=t.io[i].gsi||!a.count||a.count>120||uint64_t(a.first)+a.count>0x100000000ull)return false;
        for(unsigned j=0;j<i;++j){auto b=ranges[j];if(uint64_t(a.first)<uint64_t(b.first)+b.count&&uint64_t(b.first)<uint64_t(a.first)+a.count)return false;}
    }
    for(unsigned irq=0;irq<IsaLines;++irq){
        if(irq==2)continue; // reserved legacy cascade
        const auto& o=t.iso[irq];const uint32_t gsi=o.present?o.gsi:irq;
        for(unsigned i=0;i<t.ioCount;++i)if(gsi>=ranges[i].first&&gsi-ranges[i].first<ranges[i].count){
            for(unsigned j=0;j<irq;++j)if(out[j].valid&&out[j].gsi==gsi)return false;
            out[irq]={gsi,FirstVector+irq|electrical(o.flags)|Mask,uint8_t(i),uint8_t(gsi-ranges[i].first),true};break;
        }
        if(o.present&&!out[irq].valid)return false;
    }
    return out[0].valid;
}
}
