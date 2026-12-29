#pragma once
#include <stdint.h>
#include <stddef.h>
#include "core/identity.hpp"

namespace os::module {
constexpr uint32_t I386 = 0x014c, Magic = 0x314d534f; // OSM1
constexpr uint32_t KernelBase = 0x10000, KernelLimit = 0x38000;
// Relocatable programs are sized by their actual image, not their link
// preference. Keep this virtual ceiling in sync with the private guard.
constexpr uint32_t ProgramImageLimit=0x18000;
struct Spec {
    Id id;
    const char* name;
    const char* path;
    Role role;
    uint32_t base;
    // Network uses reserved 0x60000; Input/GUI and Audio/TUI share intervals.
    constexpr uint32_t capacity() const {
        if (role==Role::Panel) return 0x4000;
        if (id==Id::Video) return 0xc000;
        if (role==Role::Program) return ProgramImageLimit;
        return role==Role::Library || id==Id::Audio || id==Id::Input || id==Id::Network ? 0x8000 : 0x10000;
    }
    constexpr uint32_t linkBase() const { return base & ~0xffffu; }
};
inline constexpr Spec all[] = {
#define OS_MODULE(id,symbol,name,role,address,folder) {Id::symbol,name,OS_MODULE_PATH(folder,name),Role::role,address},
#include "core/modules.def"
#undef OS_MODULE
};
// One unprivileged executable class for independently built applications.
// It is intentionally absent from all[] and from the C:\OS installation list.
inline constexpr Spec external{Id::External,"USER.APP","",Role::Program,0x1000000};
constexpr const Spec* find(Id id) {
    for (auto& item : all) if (item.id==id) return &item;
    return nullptr;
}
constexpr bool layout() {
    for (auto& a : all) {
        if (a.role==Role::Program || a.id==Id::Gdi || a.id==Id::Gui || a.id==Id::ClipboardLib) {
            if (a.base!=0x1000000u) return false;
            for (auto& b:all) if (&a!=&b && a.id==b.id) return false;
            continue; // link preference only; no conventional RAM reserved
        }
        if ((a.base&(a.id==Id::Video?0xfff:0x7fff)) || a.base<KernelBase+KernelLimit ||
            (a.linkBase()!=a.base && a.role!=Role::Library && a.id!=Id::Video && a.id!=Id::Input)) return false;
        if (a.base>0x74000-a.capacity() &&
            !(a.role==Role::Library && a.base>=0x90000 && a.base<=0x98000-a.capacity())) return false;
        for (auto& b : all) {
            if (&a==&b) continue;
            if (a.id==b.id) return false;
            if (a.base<b.base+b.capacity() && b.base<a.base+a.capacity() &&
                b.role!=Role::Program && b.id!=Id::Gdi && b.id!=Id::Gui && b.id!=Id::ClipboardLib) return false;
        }
    }
    return true;
}
static_assert(layout(), "kernel, resident components, foreground and stack overlap");

// Little endian 32-bit slots in the first page, below all PE sections.
// Read bytes explicitly so host validation also works on unaligned buffers.
enum Field { Signature, Size, EntryPoint, Checksum, Version, Machine, Identity, Kind, Base,
             WritableRva, FixupCount, Fixups };
constexpr uint32_t MaxFixups=4096/4-Fixups;
inline uint32_t word(const uint8_t* data, size_t i) {
    const auto p=data+i*4;
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
inline bool valid(const Spec& spec,const uint8_t* data,size_t bytes) {
    if (!data || bytes<=4096 || bytes>spec.capacity() || (bytes&4095) ||
        word(data,Signature)!=Magic || word(data,Size)!=bytes ||
        word(data,Version)!=Abi || word(data,Machine)!=I386 ||
        word(data,Identity)!=uint32_t(spec.id) || word(data,Kind)!=uint32_t(spec.role) ||
        word(data,Base)!=spec.base || word(data,EntryPoint)<spec.base+4096 ||
        word(data,EntryPoint)>=spec.base+bytes) return false;
    const uint32_t writable=word(data,WritableRva);
    if ((writable&4095) || writable<8192 || writable>bytes ||
        word(data,EntryPoint)-spec.base>=writable) return false;
    uint32_t sum=0;
    for (size_t i=0;i<bytes/4;++i) sum+=word(data,i);
    if (sum) return false;
    const uint32_t count=word(data,FixupCount);
    if (spec.role!=Role::Program && !userLibrary(spec.id)) return count==0;
    if (!count || count>MaxFixups) return false;
    uint32_t end=4096;
    for (uint32_t i=0;i<count;++i) {
        uint32_t offset=word(data,Fixups+i);
        if (offset<end || offset>bytes-4) return false;
        const uint32_t rva=word(data+offset,0)-spec.base;
        if (rva<4096 || rva>=bytes) return false;
        end=offset+4;
    }
    return true;
}

// The host packer has reduced the PE records to sorted, disjoint HIGHLOW
// sites. Validate the entire file before touching even the first reference.
inline uint32_t placeImage(const Spec& spec,uint8_t* data,size_t bytes,uint32_t address) {
    if (!data || (spec.role!=Role::Program && !userLibrary(spec.id)) || address<0x100000 || (address&4095) ||
        !valid(spec,data,bytes) || bytes-1>UINT32_MAX-address) return 0;
    const uint32_t delta=address-spec.base;
    for (uint32_t i=0;i<word(data,FixupCount);++i) {
        uint8_t* site=data+word(data,Fixups+i);
        const uint32_t value=word(site,0)+delta;
        for (unsigned j=0;j<4;++j) site[j]=uint8_t(value>>(8*j));
    }
    return word(data,EntryPoint)+delta;
}
inline uint32_t placeProgram(const Spec& spec,uint8_t* data,size_t bytes,uint32_t address) {
    return spec.role==Role::Program?placeImage(spec,data,bytes,address):0;
}
inline uint32_t placeLibrary(const Spec& spec,uint8_t* data,size_t bytes,uint32_t address) {
    return spec.role==Role::Library && userLibrary(spec.id)?placeImage(spec,data,bytes,address):0;
}
}
