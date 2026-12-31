#pragma once
#include <stdint.h>
namespace os::x86 {
struct UserFrame {
    uint32_t gs,fs,es,ds;
    uint32_t edi,esi,ebp,savedEsp,ebx,edx,ecx,eax;
    uint32_t vector,error,eip,cs,flags,esp,ss;
};
static_assert(sizeof(UserFrame)==76,"Ring 3 interrupt frame");
}
