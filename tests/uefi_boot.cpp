#include "core/boot_info.h"
#include "core/memory.hpp"
#include <cstdio>
int main(){
    static_assert(sizeof(BootMap)==0xc08 && sizeof(BootInfo)<4096,"IA-32/x64 shared layout");
    BootMap map{};
    if(boot_range_type(7,0)!=1||boot_range_type(3,0)!=1||boot_range_type(4,0)!=1||
       boot_range_type(7,0x8000000000000000ULL)!=2||boot_range_type(5,0)!=2||
       boot_range_type(9,0)!=3||boot_range_type(10,0)!=4||boot_range_type(8,0)!=5)return 1;
    if(!boot_append_range(&map,0x100000,16,1)||!boot_append_range(&map,0x110000,16,1)||map.count!=1||map.entries[0].length!=0x20000)return 2;
    if(!boot_append_range(&map,0x110000,1,2)||map.count!=2||boot_append_range(&map,1,1,1)||boot_append_range(&map,0xfffffffffffff000ULL,2,1))return 3;
    os::memory::PagePool pool;
    if(!pool.prepare(reinterpret_cast<const os::memory::Range*>(map.entries),map.count,0x108000))return 4;
    uint32_t base=0,pages=0;
    if(!pool.region(0,base,pages)||base!=0x108000||pages!=8||!pool.region(1,base,pages)||base!=0x111000||pages!=15)return 5;
    for(unsigned i=2;i<OS_BOOT_MAX_RANGES;i++)if(!boot_append_range(&map,uint64_t(i)*0x1000000,1,2))return 6;
    if(boot_append_range(&map,0x100000000ULL,1,2)||map.count!=OS_BOOT_MAX_RANGES)return 7;
    std::puts("PASS UEFI map types, coalescing, overflow, reservation, capacity");return 0;
}
