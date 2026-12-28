#include "core/devices.h"
#include "io.h"

// PIT channel 2 only. Never touch the HPET used for IDE deadlines.
static int playing;
static void tone(unsigned hz) {
    if (!hz) {
        if (playing) out8(0x61,(uint8_t)(in8(0x61)&~3));
        playing=0;
        return;
    }
    if (hz<40 || hz>12000) return;
    unsigned divisor=1193182u/hz;
    out8(0x43,0xb6);
    out8(0x42,(uint8_t)divisor);
    out8(0x42,(uint8_t)(divisor>>8));
    out8(0x61,(uint8_t)(in8(0x61)|3));
    playing=1;
}
int driver_main(Devices* d) {
    if (!accepts_devices(d)) return DRIVER_ERROR;
    d->sound.tone=tone;
    return DRIVER_READY;
}
