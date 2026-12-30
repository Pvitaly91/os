#pragma once
#include <stdint.h>

namespace os::hal {
constexpr uint32_t ClockHz=100000000u;
// Fraction-preserving bounded conversion between arbitrary hardware units
// and the 10 ns clock contract. Accumulator arithmetic wraps deliberately.
struct ClockScale {
    uint32_t now=0,remainder=0;
    uint32_t advance(uint32_t delta,uint32_t numerator,uint32_t denominator){
        if(!denominator)return now;
        if(numerator==denominator){now+=delta;return now;}
        const uint64_t total=uint64_t(delta)*numerator+remainder;
        const uint64_t whole=total/denominator;
        remainder=uint32_t(total-whole*denominator);
        now+=uint32_t(whole);return now;
    }
};
// PIT mode 2 counter plus delivered interrupt count. A wrap already observed
// by a polling reader must not be counted again when its IRQ is delivered.
struct DownCounter {
    uint32_t phase=0,irq=0,observed=0;
    void reset(uint32_t p,uint32_t i){phase=p;irq=i;observed=0;}
    uint32_t sample(uint32_t p,uint32_t i,uint32_t period){
        if(!period||p>=period||phase>=period)return 0;
        uint32_t delta=p>=phase?p-phase:period-phase+p;
        if(p<phase)++observed;
        const uint32_t interrupts=i-irq;
        if(interrupts>observed){delta+=(interrupts-observed)*period;observed=0;}
        else observed-=interrupts;
        phase=p;irq=i;return delta;
    }
};
}
