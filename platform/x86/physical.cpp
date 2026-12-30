#include "physical.hpp"
#include "task_runtime.hpp"
#include "virtual.hpp"
#include "modules.hpp"
#include "machine.h"
#include "io.h"
#include "boot_info.hpp"
#include <string.h>

namespace os::x86 {
using namespace memory;
namespace {
PagePool* pool;
static_assert(sizeof(BootMap)==0xc08,"match e820.inc below disk scratch");
static_assert(sizeof(BootRange)==sizeof(Range),"boot range ABI");

bool enableA20() {
    // Fast A20 gate for the pc profile. Verify using one low scratch byte
    // and its +1 MiB alias, without writing anything into unclaimed high RAM.
    uint8_t value=in8(0x92);
    if (!(value&2)) out8(0x92,uint8_t((value|2)&~1u));
    volatile auto* low=reinterpret_cast<volatile uint8_t*>(0x500);
    volatile auto* high=reinterpret_cast<volatile uint8_t*>(0x100500);
    const uint8_t saved=*low;
    *low=0;
    bool ok=*high!=0;
    *low=0xff;
    if (*high!=0xff) ok=true;
    *low=saved;
    return ok;
}
void stats(MemoryStats* dest) {
    if (dest) *dest=pool->stats();
}
void* allocateVideo(uint32_t bytes) {
    // A cache is optional. Leave space for a second program image and its
    // working data, even when the display would otherwise consume all RAM.
    constexpr uint32_t reserveKiB=192; // image, task stack and editor buffer
    const auto free=pool->stats().freeKiB;
    if (free<=reserveKiB || bytes>(free-reserveKiB)*1024) return nullptr;
    return allocateBuffer(bytes,Owner::Display);
}
}

void logNumber(const char* label,uint32_t n) {
    char out[11];
    char* p=out+10;
    *p=0;
    do { *--p=char('0'+n%10); n/=10; } while (n);
    serial(label); serial(p);
}
void* allocate(uint32_t bytes,Owner owner) {
    const auto base=pool->allocate(bytes,owner);
    if (!base) return nullptr;
    void* block=reinterpret_cast<void*>(base);
    memset(block,0,((bytes-1)/PageSize+1)*PageSize);
    return block;
}
bool release(void* ptr,Owner owner) {
    return pool->release(reinterpret_cast<uint32_t>(ptr),owner);
}
void* allocatePagesUpTo(uint32_t pages,Owner owner,uint32_t& granted) {
    const auto base=pool->allocateUpTo(pages,owner,granted);
    if(base)memset(reinterpret_cast<void*>(base),0,granted*PageSize);
    return reinterpret_cast<void*>(base);
}
uint32_t physicalOwnedPages(uint32_t address,Owner owner) {return pool->ownedPages(address,owner);}
uint32_t physicalFreePages(){return pool->freePages();}
void* allocateBuffer(uint32_t bytes,Owner owner) {
    if(auto* p=allocate(bytes,owner))return p;
    return vm::allocateKernel(bytes,owner);
}
bool releaseBuffer(void* ptr,Owner owner) {
    return vm::kernelAliasAddress(reinterpret_cast<uint32_t>(ptr))?vm::releaseKernel(ptr,owner):release(ptr,owner);
}
void memoryDetails(MemoryDetails& d) {d=pool->details();}
uint32_t reclaim(Owner owner) {return pool->releaseAll(owner);}
bool physicalRegion(unsigned i,uint32_t& base,uint32_t& pages) { return pool->region(i,base,pages); }
const OsMemory appMemory={
    [](uint32_t bytes)->void* {
        const auto id=currentTask();
        return id ? vm::allocateCurrent(bytes,id) : nullptr;
    },
    [](void* ptr)->int {
        const auto id=currentTask();
        return id && vm::releaseCurrent(ptr,id);
    },stats
};
const OsMemory videoMemory={
    allocateVideo,
    [](void* ptr)->int{return releaseBuffer(ptr,Owner::Display);},stats
};

bool initMemory(PagePool& storage) {
    pool=&storage;
    const auto& map=bootMap();
    const auto bytes=module::word(reinterpret_cast<const uint8_t*>(module::KernelBase),module::Size);
    if (bytes<=PageSize || bytes>=module::KernelLimit || (bytes&(PageSize-1)) ||
        map.signature!=OS_BOOT_MAP_SIGNATURE || !pool->prepare(reinterpret_cast<const Range*>(map.entries),map.count,bootReservedEnd(),vm::PrivateBase)) {
        serial("MEM ERROR no usable E820 map\r\n");
        return false;
    }
    if (!bootInfo() && !enableA20()) {
        serial("MEM ERROR A20\r\n");
        return false;
    }
    const auto meta=pool->metadataAddress(),pages=(pool->metadataBytes()+PageSize-1)/PageSize;
    if(!meta || !pool->attach(reinterpret_cast<void*>(meta),pages*PageSize,meta,pages)){
        serial("MEM ERROR metadata reservation\r\n");return false;
    }
    logNumber("MEM KERNEL base=",module::KernelBase);logNumber(" bytes=",bytes);serial("\r\n");
    const auto initial=pool->stats();
    logNumber("MEM E820 entries=",map.count);
    logNumber(" managedKiB=",initial.totalKiB);
    logNumber(" largestKiB=",initial.largestKiB);
    serial("\r\n");
    logNumber("MEM META pages=",pages);logNumber(" bytes=",pool->metadataBytes());serial("\r\n");
    // Touch only pages owned by the test, including a page boundary. A
    // second allocation must not see data from the previous owner.
    auto* a=static_cast<volatile uint8_t*>(allocate(PageSize+1,Owner::Kernel));
    auto* b=static_cast<volatile uint8_t*>(allocate(1,Owner::Kernel));
    if (!a || !b) {
        reclaim(Owner::Kernel);
        serial("MEM ERROR insufficient RAM for startup\r\n");
        return false;
    }
    a[0]=0x37; a[PageSize]=0xb8; b[0]=0xaa;
    bool ok=a[0]==0x37 && a[PageSize]==0xb8 && b[0]==0xaa &&
            !appMemory.release(const_cast<uint8_t*>(b));
    reclaim(Owner::Kernel);
    auto* c=static_cast<volatile uint8_t*>(allocate(PageSize*2,Owner::Kernel));
    ok=ok && c && c==a && c[0]==0 && c[PageSize]==0;
    reclaim(Owner::Kernel);
    if (!ok || pool->stats().freeKiB!=initial.freeKiB) {
        serial("MEM ERROR page self-test\r\n");
        return false;
    }
    serial("MEM READY\r\n");
    return true;
}
bool memoryIdle() {
    const auto s=pool->stats();
    const auto d=pool->details();
    logNumber("MEM DETAIL extents=",d.freeExtents);logNumber(" allocations=",d.allocations);
    logNumber(" failures=",d.failedAllocations);logNumber(" searchSteps=",d.searchSteps);serial("\r\n");
    logNumber("MEM EXIT blocks=",s.blocks);
    logNumber(" freeKiB=",s.freeKiB);
    logNumber(" peakKiB=",s.peakKiB);
    serial("\r\n");
    return s.freeKiB==s.totalKiB && !s.blocks;
}
}
