#pragma once
#include "apps/user_api.hpp"
namespace os::shared_demo {
constexpr uint32_t Try=0x10, Modify=0x11, ReadFault=0x12, Retired=0x13, OwnerExit=0x14, Ack=0x15;
constexpr uint32_t Bytes=256*1024+13, Rounded=(Bytes+4095)&~4095u;
inline uint8_t pattern(uint32_t i) { return uint8_t(i^(i>>12)^0x5a); }
inline bool verify(uint32_t address,bool changed) {
    const auto* p=reinterpret_cast<const volatile uint8_t*>(address);
    for (uint32_t i=0;i<Bytes;++i)
        if (p[i]!=uint8_t(pattern(i)^(changed?0xff:0))) return false;
    return p[Rounded-1]==0;
}
inline bool view(const user::SharedView& v,uint32_t rights) {
    return v.address && !(v.address&4095) && v.bytes==Bytes && v.mappedBytes==Rounded &&
           v.rights==rights && !user::release(reinterpret_cast<void*>(v.address));
}
}
