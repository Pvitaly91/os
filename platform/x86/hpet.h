#pragma once
#include <stdint.h>

// Free-running QEMU pc HPET, 10 ns per tick. No legacy IRQ replacement.
static inline int hpet_start(void) {
    volatile uint32_t* hpet=(volatile uint32_t*)0xfed00000u;
    if (hpet[1]!=10000000u) return 0;
    hpet[4]=(hpet[4]&~2u)|1u;
    return 1;
}
static inline uint32_t hpet_ticks(void) {
    return *(volatile const uint32_t*)0xfed000f0u;
}
