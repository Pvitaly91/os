#pragma once
#include <stdint.h>
namespace os::smp {
constexpr uint32_t MaxRounds=2000000;
struct Info {uint32_t detected,online,bspId,active,completed,remote,ipi;};
struct Compute {uint32_t seed,rounds,result,cpu;};
// Cumulative 10 ms busy ticks per online APIC ID, including kernel compute jobs.
struct CpuRow {uint32_t id,busyTicks;};
struct CpuStats {uint32_t wallTicks,count;CpuRow rows[256];};
inline bool valid(uint32_t rounds){return rounds&&rounds<=MaxRounds;}
inline uint32_t work(uint32_t x,uint32_t rounds){
    for(uint32_t i=0;i<rounds;++i){x^=x<<13;x^=x>>17;x^=x<<5;x+=0x9e3779b9u+i;}
    return x;
}
}
