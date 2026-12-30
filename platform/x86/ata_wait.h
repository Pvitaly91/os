#pragma once
#include <stdint.h>

enum { ATA_BUSY=0x80, ATA_DF=0x20, ATA_DRQ=8, ATA_ERR=1 };
enum { ATA_OK=0, ATA_ERROR=-1, ATA_TIMEOUT=-2, ATA_NO_CLOCK=-3 };
// HAL monotonic clock: 10 ns/tick. Five seconds is a per-phase deadline,
// below both the 32-bit wrap period (~43 s) and the normal COM1 watchdog.
enum { ATA_TIMEOUT_TICKS=500000000u };

typedef struct {
    uint8_t status;
    uint32_t polls, start;
} AtaWait;

static inline int ata_poll_scheduled(AtaWait* w, int data, int check_error,
                           uint8_t (*sample)(void), uint32_t (*now)(void),void (*checkpoint)(int)) {
    w->start=now();
    uint32_t previous=w->start;
    unsigned stagnant=0;
    w->polls=0;
    for (;;) {
        uint8_t s=w->status=sample();
        ++w->polls;
        if (!s || s==0xff) return ATA_ERROR;
        if (!(s & ATA_BUSY)) {
            if (check_error && (s & (ATA_ERR|ATA_DF))) return ATA_ERROR;
            if (!!(s & ATA_DRQ)==data) return ATA_OK;
        }
        // Amortize MMIO. Unsigned subtraction also covers a counter wrap.
        if (!(w->polls & 255u)) {
            uint32_t t=now();
            if ((uint32_t)(t-w->start)>=ATA_TIMEOUT_TICKS) return ATA_TIMEOUT;
            if (t!=previous) stagnant=0;
            else if (++stagnant==256) return ATA_NO_CLOCK;
            previous=t;
            if(checkpoint)checkpoint(1);
        }
    }
}
static inline int ata_poll(AtaWait* w,int data,int check_error,uint8_t (*sample)(void),uint32_t (*now)(void)){
    return ata_poll_scheduled(w,data,check_error,sample,now,0);
}
