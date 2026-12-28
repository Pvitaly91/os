#pragma once
#include "core/memory.hpp"

namespace os::x86 {
bool initMemory(memory::PagePool& pool);
bool physicalRegion(unsigned i,uint32_t& base,uint32_t& pages);
void* allocate(uint32_t bytes,memory::Owner owner);
bool release(void* ptr,memory::Owner owner);
void* allocatePagesUpTo(uint32_t pages,memory::Owner owner,uint32_t& granted);
uint32_t physicalOwnedPages(uint32_t address,memory::Owner owner);
uint32_t physicalFreePages();
void* allocateBuffer(uint32_t bytes,memory::Owner owner);
bool releaseBuffer(void* ptr,memory::Owner owner);
void memoryDetails(MemoryDetails& details);
uint32_t reclaim(memory::Owner owner);
void logNumber(const char* label,uint32_t n);
bool memoryIdle();
extern const OsMemory appMemory,videoMemory;
}
