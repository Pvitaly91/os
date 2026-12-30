#pragma once
#include "core/power.hpp"
namespace os::x86 {
void initPower();
uint32_t firmwareHpet();
void finishPower();
power::Status powerStatus();
bool setPowerMode(uint32_t);
void cancelPowerMode();
uint32_t powerMode();
}
