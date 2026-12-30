#pragma once
#include <stdint.h>

namespace os::memory_demo {
constexpr uint32_t Magic=0x4d454d33u, Bytes=512*1024, Alias=0xe0000000u;
struct Args {uint32_t magic,bytes;};
}
