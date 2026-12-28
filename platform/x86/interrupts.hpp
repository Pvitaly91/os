#pragma once
#include "core/interrupt_api.h"

namespace os::x86 {
extern const OsInterrupts interrupts;
bool prepareInterrupts(void* storage);
bool startTimer();
void stopInterrupts();
uint32_t timerTicks();
void idleInterrupt();
}
