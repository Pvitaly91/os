#pragma once
#include <stdint.h>
#include "modules.hpp"

namespace os::x86::vm {
constexpr uint32_t Page=4096, Entries=1024;
constexpr uint32_t PrivateBase=0xc0000000u, PrivateEnd=0xe0000000u;
constexpr uint32_t KernelAliasBase=PrivateEnd, KernelAliasEnd=0xf0000000u;
constexpr bool kernelAliasAddress(uint32_t va){return va>=KernelAliasBase && va<KernelAliasEnd;}
constexpr uint32_t ImageBase=PrivateBase, StackBase=PrivateBase+os::module::ProgramImageLimit+Page,
                   HeapBase=PrivateBase+0x40000, SharedBase=0xcc000000u, LibraryBase=SharedBase-0x400000u,
                   HeapEnd=LibraryBase;
constexpr uint32_t LibraryStride=0x10000, LibrarySlots=module::UserLibraryCount;
constexpr uint32_t Present=1, Write=2, User=4, Uncached=0x18,
                   BlockFirst=0x200, BlockLast=0x400, AddressMask=0xfffff000u;
constexpr unsigned directoryIndex(uint32_t va) { return va>>22; }
constexpr unsigned pageIndex(uint32_t va) { return (va>>12)&1023; }
constexpr uint32_t pageCount(uint32_t bytes) { return bytes ? (bytes-1)/Page+1 : 0; }
constexpr bool inside(uint32_t base,uint32_t pages,uint32_t lo,uint32_t hi) {
    return pages && !(base&(Page-1)) && base>=lo && base<hi && pages<=(hi-base)/Page;
}
constexpr bool privateAddress(uint32_t va) { return va>=PrivateBase && va<PrivateEnd; }
static_assert(StackBase==ImageBase+os::module::ProgramImageLimit+Page && HeapBase>StackBase+128*1024,"private guard pages");
static_assert(LibraryBase+LibrarySlots*LibraryStride<=SharedBase,"library window");
}
