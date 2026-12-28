#pragma once
#include <stdint.h>

static __inline uint8_t in8(uint16_t port) {
    uint8_t x;
    __asm {
        mov dx, port
        in al, dx
        mov x, al
    }
    return x;
}
static __inline void out8(uint16_t port, uint8_t x) {
    __asm {
        mov dx, port
        mov al, x
        out dx, al
    }
}
static __inline uint16_t in16(uint16_t port) {
    uint16_t x;
    __asm {
        mov dx, port
        in ax, dx
        mov x, ax
    }
    return x;
}
static __inline void out16(uint16_t port, uint16_t x) {
    __asm {
        mov dx, port
        mov ax, x
        out dx, ax
    }
}
