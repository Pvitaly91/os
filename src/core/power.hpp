#pragma once
#include <stdint.h>

namespace os::power {
constexpr uint32_t Unknown=0xffffffffu;
enum Mode:uint32_t { PowerOff=1, Restart=2 };
enum Flags:uint32_t { Firmware=1, RootTable=2, FixedTable=4, Shutdown=8, Reset=16,
    LegacyReset=32, ReducedHardware=64, StaticAml=128 };
struct Status {
    uint32_t flags=0,revision=0,sleepMask=0,batteries=0;
    uint32_t batteryState=Unknown,unit=Unknown,design=Unknown,lastFull=Unknown,
        remaining=Unknown,rate=Unknown,voltage=Unknown,acOnline=Unknown;
};
static_assert(sizeof(Status)==48,"power wire ABI");
}
