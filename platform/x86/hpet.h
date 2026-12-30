#pragma once
#include "core/hal_clock.h"
// Internal compatibility name only; all kernel clients consume HAL time.
static inline uint32_t hpet_ticks(void){return hal_clock_now();}
