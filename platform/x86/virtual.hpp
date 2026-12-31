#pragma once
#include "virtual_layout.hpp"
#include "core/memory.hpp"

namespace os::x86::vm {
using Directory=uint32_t*;
bool initialize();
bool shutdown();
Directory kernel();
Directory create(void* image,uint32_t bytes,uint32_t writable,void* stack,uint32_t stackBytes,uint32_t reserved=0);
bool userRange(uint32_t address,uint32_t bytes,bool write);
bool destroy(Directory);
int mapMmio(uint32_t physical,uint32_t bytes);
void* allocateCurrent(uint32_t bytes,uint32_t id);
bool releaseCurrent(void* address,uint32_t id);
// AP exclusive-CR3 operations. False means no mutation and BSP continuation.
bool tryAllocateRemote(Directory,uint32_t bytes,uint32_t id,uint32_t& result);
bool tryReleaseRemote(Directory,uint32_t address,uint32_t id,uint32_t& result);
void* allocateKernel(uint32_t bytes,memory::Owner owner);
bool releaseKernel(void* ptr,memory::Owner owner);
Directory current();
uint32_t residentKiB(Directory dir);
bool mapLibrary(unsigned slot,uint32_t code,uint32_t data,uint32_t bytes,uint32_t readonlyBytes);
bool unmapLibrary(Directory dir,unsigned slot,uint32_t code,uint32_t data,uint32_t bytes,uint32_t readonlyBytes);
bool mapShared(unsigned slot,uint32_t physical,uint32_t bytes,bool write);
bool unmapShared(Directory dir,unsigned slot,uint32_t physical,uint32_t bytes);
bool tryMapSharedRemote(Directory,unsigned slot,uint32_t physical,uint32_t bytes,bool write,bool& ok);
bool tryUnmapSharedRemote(Directory,unsigned slot,uint32_t physical,uint32_t bytes,bool& ok);
bool faultProbe(uint32_t& ip,uint32_t error,uint32_t address);
}
