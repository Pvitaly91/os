#include "core/hardware_resources.hpp"
#include <cstdio>
#include <cstdlib>
using namespace os::resource;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"resources.cpp:%d %s\n",__LINE__,#x);return 1;}}while(0)
static bool oom=false;
static unsigned allocations=0,frees=0;
static void* alloc(uint32_t n){if(oom)return nullptr;auto p=std::malloc(n);if(p)++allocations;return p;}
static void release(void* p){if(p){++frees;std::free(p);}}
int main(){
    Ledger l;Record r{};uint64_t base=0;
    CHECK(l.observe({1,Io,Fixed,0,0xc000,16},alloc,release));
    CHECK(l.observe({2,Io,Fixed,0,0xcf8,8},alloc,release));
    CHECK(l.firstFit(3,Io,0xc000,0xd000,256,256,base)&&base==0xc100);
    CHECK(l.claim({3,Io,Assigned,0,base,256},alloc,release));
    CHECK(l.usable(3,Io,0));
    CHECK(!l.claim({4,Io,Assigned,0,0xc180,32},alloc,release));
    CHECK(l.observe({4,Io,Firmware,0,0xc180,32},alloc,release));
    CHECK(!l.usable(3,Io,0)&&l.read(2,r)&&(r.flags&Conflict));
    l.remove(4);CHECK(l.usable(3,Io,0));
    l.remove(3);CHECK(l.firstFit(3,Io,0xc000,0xd000,256,256,base)&&base==0xc100);
    CHECK(l.claim({5,Irq,Fixed,0,12,1},alloc,release));
    CHECK(l.observe({6,Irq,Firmware|Hint,0,12,1},alloc,release));
    CHECK(l.usable(5,Irq,0)&&!l.claim({6,Irq,Assigned,0,12,1},alloc,release));
    CHECK(l.claim({6,Irq,Shared,1,11,1},alloc,release));
    CHECK(l.claim({7,Irq,Shared,1,11,1},alloc,release));
    CHECK(!l.claim({8,Irq,Assigned,1,11,1},alloc,release));
    CHECK(!l.claim({8,DmaChannel,Assigned,0,4,1},alloc,release));
    CHECK(l.claim({8,DmaChannel,Assigned,0,3,1},alloc,release));
    CHECK(!l.claim({9,DmaChannel,Assigned,0,3,1},alloc,release));
    CHECK(l.claim({8,DmaBuffer,Assigned,0,0x400000,10240},alloc,release));
    CHECK(!l.claim({9,DmaBuffer,Assigned,0,0x400fff,1},alloc,release));
    CHECK(l.claim({8,Mmio,Assigned,0,0x120000000ull,0x10000},alloc,release));
    CHECK(!l.claim({9,Mmio,Assigned,0,0x120000001ull,0x1000},alloc,release));
    CHECK(!l.claim({9,Mmio,Assigned,0,UINT64_MAX-7,8},alloc,release));
    CHECK(!l.firstFit(9,Io,0,0x10000,1,3,base));
    l.remove(8,DmaBuffer);CHECK(l.usable(8,DmaChannel,0));
    CHECK(l.claim({9,DmaBuffer,Assigned,0,0x400fff,1},alloc,release));
    CHECK(l.observe({900,Mmio,Firmware|Estimated,0,0xfebf0000,65536},alloc,release));
    CHECK(!l.usable(900,Mmio,0));
    CHECK(l.refine({900,Mmio,Firmware,0,0xfebf0000,256}));
    CHECK(l.usable(900,Mmio,0));
    CHECK(!l.refine({900,Mmio,Firmware,0,0xfebf0000,4096}));
    CHECK(l.observe({901,Mmio,Firmware|Estimated,0,0xfebf1000,4096},alloc,release));
    CHECK(!l.relocateEstimate({901,Mmio,Assigned,0,0xfebf0000,256},0xfebf1000));
    CHECK(l.relocateEstimate({901,Mmio,Assigned,0,0xfeb00000,256},0xfebf1000));
    CHECK(l.usable(901,Mmio,0));
    for(unsigned n=0;n<600;++n)CHECK(l.claim({100+n,Mmio,Assigned,0,0x80000000ull+n*4096,4096},alloc,release));
    CHECK(l.catalog().count>600);
    l.clear(release);CHECK(allocations==frees);
    for(unsigned i=0;i<32;++i)CHECK(l.claim({i+1,Io,Assigned,0,i,1},alloc,release));
    oom=true;CHECK(!l.claim({100,Io,Assigned,0,32,1},alloc,release));
    CHECK(l.catalog().count==32&&(l.catalog().flags&Incomplete));
    CHECK(!l.firstFit(100,Io,0,65536,1,1,base)&&!l.usable(1,Io,0));
    l.clear(release);CHECK(allocations==frees);
    std::puts("PASS resources: I/O, MMIO64, IRQ hints/sharing, DMA channels/buffers, conflicts, reuse, growth, OOM");
    return 0;
}
