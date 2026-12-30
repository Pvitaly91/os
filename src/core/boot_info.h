#pragma once
#include <stdint.h>

// Fixed-width handoff, independent of EFI pointer size. The BIOS path keeps
// its existing E820 map. The UEFI loader places this immediately after the
// verified flat kernel image, followed by its trampoline and boot stack.
#define OS_BOOT_MAGIC 0x55454649u
#define OS_BOOT_MAP_SIGNATURE 0x534d4150u
#define OS_BOOT_MAX_RANGES 128u
#define OS_BOOT_EXTRA_BYTES (128u*1024u)
#define OS_BOOT_TARGET_MAGIC "OSGPT01"
typedef struct { uint8_t magic[8],partition[16]; } BootTarget;
typedef struct { uint64_t base,length; uint32_t type,attributes; } BootRange;
typedef struct { uint32_t signature,count; BootRange entries[OS_BOOT_MAX_RANGES]; } BootMap;
typedef struct { uint32_t base,bytes,width,height,pitch; } BootFramebuffer;
typedef struct {
    BootMap map;
    uint32_t magic,bytes,reservedEnd,rsdp;
    BootFramebuffer framebuffer;
    // GPT unique partition GUID (on-disk byte order); zero for legacy SFD.
    uint8_t systemPartition[16];
} BootInfo;

// UEFI memory types (UEFI 2.x). Runtime and reserved regions are never made
// allocatable. Boot services and loader allocations are reclaimable only
// after ExitBootServices; the kernel+handoff span is separately excluded.
static __inline uint32_t boot_range_type(uint32_t type,uint64_t attributes) {
    if(attributes & 0x8000000000000000ULL) return 2;
    if(type>=1 && type<=4 || type==7) return 1;
    if(type==9)return 3;
    if(type==10)return 4;
    if(type==8)return 5;
    return 2;
}
static __inline int boot_append_range(BootMap* map,uint64_t base,uint64_t pages,uint32_t type) {
    if(!pages)return 1;
    if((base&4095) || pages>(UINT64_MAX-base)/4096)return 0;
    uint64_t length=pages*4096;
    if(map->count) {
        BootRange* previous=&map->entries[map->count-1];
        if(previous->base+previous->length==base && previous->type==type) {
            previous->length+=length;return 1;
        }
    }
    if(map->count>=OS_BOOT_MAX_RANGES)return 0;
    BootRange* r=&map->entries[map->count++];r->base=base;r->length=length;r->type=type;r->attributes=1;return 1;
}
