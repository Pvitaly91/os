#pragma once
#include <stdint.h>
namespace os::x86 {
constexpr uint32_t PitInputHz=1193182, PitRate=100, PitDivisor=(PitInputHz+PitRate/2)/PitRate;
uint32_t saveInterrupts();
void restoreInterrupts(uint32_t);
bool startClock();
uint32_t clockNow();
void pitClockStarted();
void pitClockInterrupt();
bool hpetActive();
}
