#pragma once
#include "core/power.hpp"
#include "core/apic_topology.hpp"
namespace os::x86 {
void initPower();
uint32_t firmwareHpet();
const apic::Topology& firmwareApic();
void finishPower();
power::Status powerStatus();
bool setPowerMode(uint32_t);
void cancelPowerMode();
uint32_t powerMode();
}
