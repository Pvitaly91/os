#pragma once
#include "core/memory_api.h"

namespace os::memory {
constexpr uint32_t PageSize=4096, MaxRanges=128;
struct Range {
    uint64_t base,length;
    uint32_t type,attributes;
};
static_assert(sizeof(Range)==24,"BIOS descriptor size");
enum class Owner : uint32_t { Image, Application, Display, Kernel, Stack, PageTable, Shared, Library, FileCache };
constexpr Owner taskOwner(uint32_t id) { return Owner(0x80000000u|id); }

// Physical extents, serialized by the caller. Eight bytes per usable physical
// page, including holes only in the E820 extent list (not the metadata).
// Free extent heads form an address-sorted, coalescing list. Allocated heads
// contain owner and length; interior descriptors are zero. No block quota.
class PagePool {
    struct Span { uint32_t begin,end,index; }; // page numbers, end exclusive
    struct Frame {uint32_t length,link;};
    static constexpr uint32_t None=0xffffffffu, Free=0x80000000u, Reserved=0x40000000u, CountMask=0x3fffffffu;
    Span available[MaxRanges];
    Frame* frames=nullptr;
    uint32_t regions=0,blocks=0,total=0,used=0,peak=0,frameCount=0,head=None,metadata=0;
    uint32_t calls=0,failures=0,searches=0,largestUpper=0;
    const Span* spanForIndex(uint32_t index) const;
    uint32_t indexOf(uint32_t address) const;
    uint32_t addressOf(uint32_t index) const;
    uint32_t releaseIndex(uint32_t index);
    uint32_t take(uint32_t pages,Owner owner,bool partial,uint32_t& granted);
public:
    // Phase 1 parses E820 without touching RAM; phase 2 attaches storage.
    // Boot reserves storage from a usable range, while host tests supply it.
    bool prepare(const Range* map,uint32_t count,uint32_t firstAddress,uint64_t limit=uint64_t(1)<<32);
    uint32_t metadataBytes() const {return frameCount*sizeof(Frame);}
    uint32_t metadataAddress() const;
    bool attach(void* storage,uint32_t bytes,uint32_t reservedBase=0,uint32_t reservedPages=0);
    bool region(unsigned i,uint32_t& base,uint32_t& pages) const {
        if (i>=regions) return false;
        base=available[i].begin*PageSize;
        pages=available[i].end-available[i].begin;
        return true;
    }
    uint32_t allocate(uint32_t bytes,Owner owner);
    // Prefer an exact contiguous fit; otherwise return the largest available
    // extent, at most requestedPages. Caller owns transactional rollback.
    uint32_t allocateUpTo(uint32_t requestedPages,Owner owner,uint32_t& grantedPages);
    uint32_t ownedPages(uint32_t address,Owner owner) const;
    uint32_t freePages() const {return total-used;}
    bool release(uint32_t address,Owner owner);
    uint32_t releaseAll(Owner owner);
    MemoryStats stats() const;
    MemoryDetails details() const;
};
}
