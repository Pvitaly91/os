#pragma once
#include <stdint.h>

// A single CPU calls handlers with interrupts masked. A handler must not
// block, allocate, or access the filesystem. Only resident drivers register.
typedef void (*IrqHandler)(void);
typedef struct {
    uint32_t frequency, ticks, keyboard, mouse, idle, spurious, unhandled;
} InterruptStats;
typedef void (*ReadInterruptStats)(InterruptStats* result);
typedef struct {
    int (*attach)(unsigned line,IrqHandler handler);
    int (*detach)(unsigned line,IrqHandler handler);
    // Called by foreground code with interrupts enabled. ready() must be
    // bounded and safe to call with interrupts masked.
    void (*wait)(int (*ready)(void));
    ReadInterruptStats stats;
} OsInterrupts;
