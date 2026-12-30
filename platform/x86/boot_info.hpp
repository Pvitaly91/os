#pragma once
#include "core/boot_info.h"
namespace os::x86 {
const BootInfo* bootInfo();
const BootMap& bootMap();
uint32_t bootReservedEnd();
}
