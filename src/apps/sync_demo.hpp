#pragma once
#include "apps/user_api.hpp"
namespace os::sync_demo {
constexpr uint32_t Access=0x20, Work=0x21, CloseWait=0x22, FaultHolder=0x23, StopWait=0x24, Ack=0x25;
struct WorkArgs { uint32_t shared,event,semaphore; };
inline bool handle(uint32_t h) { return h && h<0x80000000u; }
}
