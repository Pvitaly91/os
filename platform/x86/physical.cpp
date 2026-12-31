#include "physical.hpp"
#include "task_runtime.hpp"
#include "virtual.hpp"
#include "modules.hpp"
#include "machine.h"
#include "io.h"
#include "boot_info.hpp"
#include "smp_runtime.hpp"
#include "smp_lock.hpp"
#include "storage/block.h"
#include "storage/block_io.h"
#include "storage/metadata_lock.h"
#include <string.h>
extern "C" int storage_block_dispatch(unsigned,void(*)(void*),void*);
extern "C" void storage_checkpoint(int);

namespace os::x86 {
using namespace memory;
namespace {
PagePool* pool;
SpinLock poolLock,cacheLock,metadataLock,blockIoLock;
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
    if(dest){
        MemoryStats snapshot{};
        {IrqSpinGuard guard(poolLock,smpCanSchedule());snapshot=pool->stats();}
        *dest=snapshot;
    }
}
void* allocateVideo(uint32_t bytes) {
    // A cache is optional. Leave space for a second program image and its
    // working data, even when the display would otherwise consume all RAM.
    constexpr uint32_t reserveKiB=192; // image, task stack and editor buffer
    MemoryStats snapshot{};stats(&snapshot);const auto free=snapshot.freeKiB;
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
    uint32_t base;
    {IrqSpinGuard guard(poolLock,smpCanSchedule());base=pool->allocate(bytes,owner);}
    if(!base && bytes && owner!=Owner::FileCache && block_cache_trim(0)){
        IrqSpinGuard guard(poolLock,smpCanSchedule());base=pool->allocate(bytes,owner);
    }
    if (!base) return nullptr;
    void* block=reinterpret_cast<void*>(base);
    memset(block,0,((bytes-1)/PageSize+1)*PageSize);
    return block;
}
bool release(void* ptr,Owner owner) {
    IrqSpinGuard guard(poolLock,smpCanSchedule());
    return pool->release(reinterpret_cast<uint32_t>(ptr),owner);
}
void* allocatePagesUpTo(uint32_t pages,Owner owner,uint32_t& granted) {
    uint32_t base;
    {IrqSpinGuard guard(poolLock,smpCanSchedule());base=pool->allocateUpTo(pages,owner,granted);}
    if(!base && pages && owner!=Owner::FileCache && block_cache_trim(0)){IrqSpinGuard guard(poolLock,smpCanSchedule());base=pool->allocateUpTo(pages,owner,granted);}
    if(base)memset(reinterpret_cast<void*>(base),0,granted*PageSize);
    return reinterpret_cast<void*>(base);
}
uint32_t physicalOwnedPages(uint32_t address,Owner owner) {IrqSpinGuard guard(poolLock,smpCanSchedule());return pool->ownedPages(address,owner);}
uint32_t physicalFreePages(){IrqSpinGuard guard(poolLock,smpCanSchedule());return pool->freePages();}
void* allocateBuffer(uint32_t bytes,Owner owner) {
    if(auto* p=allocate(bytes,owner))return p;
    return vm::allocateKernel(bytes,owner);
}
bool releaseBuffer(void* ptr,Owner owner) {
    return vm::kernelAliasAddress(reinterpret_cast<uint32_t>(ptr))?vm::releaseKernel(ptr,owner):release(ptr,owner);
}
void memoryDetails(MemoryDetails& d) {IrqSpinGuard guard(poolLock,smpCanSchedule());d=pool->details();}
uint32_t reclaim(Owner owner) {IrqSpinGuard guard(poolLock,smpCanSchedule());return pool->releaseAll(owner);}
bool physicalRegion(unsigned i,uint32_t& base,uint32_t& pages) {IrqSpinGuard guard(poolLock,smpCanSchedule());return pool->region(i,base,pages);}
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
#ifndef OS_IDE_TRACE
    const BlockCacheHooks cacheHooks{
        []()->void*{return allocate(PageSize,Owner::FileCache);},
        [](void* p){if(!release(p,Owner::FileCache))serial("CACHE RELEASE ERROR\r\n");},
        []()->unsigned{const auto free=physicalFreePages();return free>4096?(free/64>128?128:free/64):0;},
        []()->uint32_t{const auto flags=saveInterrupts();cacheLock.lock();return flags;},
        [](uint32_t flags){cacheLock.unlock();restoreInterrupts(flags);}
    };
    block_cache_init(&cacheHooks);
#endif
    metadata_lock_init(
        []()->uint32_t{const auto flags=saveInterrupts();metadataLock.lock();return flags;},
        [](uint32_t flags){metadataLock.unlock();restoreInterrupts(flags);});
    const BlockIoHooks ioHooks{
        []()->uint32_t{const auto flags=saveInterrupts();blockIoLock.lock();return flags;},
        [](uint32_t flags){blockIoLock.unlock();restoreInterrupts(flags);},
        storage_block_dispatch,storage_checkpoint
    };
    block_io_init(&ioHooks);
    serial("MEM READY\r\n");
    return true;
}
bool memoryIdle() {
    block_cache_trim(0);BlockCacheStats cache{};block_cache_stats(&cache);
    logNumber("CACHE EXIT pages=",cache.pages);logNumber(" pins=",cache.pinned);logNumber(" hits=",cache.hits);
    logNumber(" misses=",cache.misses);logNumber(" snapshots=",cache.snapshots);logNumber(" evictions=",cache.evictions);
    logNumber(" invalidations=",cache.invalidations);logNumber(" peak=",cache.peak);serial("\r\n");
    BlockWritebackStats wb{};block_writeback_stats(&wb);
    logNumber("WRITEBACK EXIT queued=",wb.queued);logNumber(" flushes=",wb.flushes);logNumber(" failed=",wb.failed);logNumber(" active=",wb.active);serial("\r\n");
    MetadataLockStats ml{};metadata_lock_stats(&ml);
    logNumber("META LOCK EXIT acquired=",ml.acquired);logNumber(" conflicts=",ml.conflicts);
    logNumber(" peak=",ml.peak);logNumber(" active=",ml.active);logNumber(" invalid=",ml.invalid);serial("\r\n");
    BlockTransactionStats tx{};block_tx_stats(&tx);
    logNumber("WAL3 EXIT begun=",tx.begun);logNumber(" committed=",tx.committed);logNumber(" aborted=",tx.aborted);
    logNumber(" conflicts=",tx.conflicts);logNumber(" full=",tx.full);logNumber(" peak=",tx.peak);
    logNumber(" active=",tx.active);logNumber(" pending=",tx.pending);logNumber(" explicit=",tx.explicitCommitted);serial("\r\n");
    BlockIoStats io{};block_io_stats(&io);
    logNumber("BLOCK IO EXIT submitted=",io.submitted);logNumber(" completed=",io.completed);
    logNumber(" failed=",io.failed);logNumber(" cancelled=",io.cancelled);
    logNumber(" queued=",io.queued);logNumber(" active=",io.active);logNumber(" peakQueued=",io.peakQueued);
    logNumber(" peakActive=",io.peakActive);logNumber(" dispatched=",io.dispatched);
    logNumber(" reads=",io.reads);logNumber(" writes=",io.writes);logNumber(" flushes=",io.flushes);
    logNumber(" waits=",io.waits);serial("\r\n");
    const auto s=pool->stats();
    const auto d=pool->details();
    logNumber("MEM DETAIL extents=",d.freeExtents);logNumber(" allocations=",d.allocations);
    logNumber(" failures=",d.failedAllocations);logNumber(" searchSteps=",d.searchSteps);serial("\r\n");
    logNumber("MEM EXIT blocks=",s.blocks);
    logNumber(" freeKiB=",s.freeKiB);
    logNumber(" peakKiB=",s.peakKiB);
    serial("\r\n");
    return s.freeKiB==s.totalKiB && !s.blocks && !wb.active && !ml.active && !ml.invalid && !tx.active && !tx.pending &&
        !io.active && !io.queued && io.submitted==io.completed+io.cancelled;
}
}
