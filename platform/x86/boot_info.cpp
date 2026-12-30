#include "boot_info.hpp"
#include "modules.hpp"
namespace os::x86 {
namespace {const BootInfo* info;}
const BootInfo* bootInfo(){return info;}
const BootMap& bootMap(){return info?info->map:*reinterpret_cast<const BootMap*>(0x5000);}
uint32_t bootReservedEnd(){
    return info?info->reservedEnd:module::KernelBase+module::word(reinterpret_cast<const uint8_t*>(module::KernelBase),module::Size);
}
}
extern "C" int set_boot_info(const BootInfo* p){
    using namespace os;
    const auto end=module::KernelBase+module::word(reinterpret_cast<const uint8_t*>(module::KernelBase),module::Size);
    if(!p)return 1;
    if(reinterpret_cast<uint32_t>(p)!=end||end>0xc0000000u-OS_BOOT_EXTRA_BYTES||
       p->magic!=OS_BOOT_MAGIC||p->bytes!=sizeof(BootInfo)||p->reservedEnd!=end+OS_BOOT_EXTRA_BYTES||
       p->map.signature!=OS_BOOT_MAP_SIGNATURE||!p->map.count||p->map.count>OS_BOOT_MAX_RANGES)return 0;
    os::x86::info=p;return 1;
}
