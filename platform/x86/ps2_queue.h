#pragma once
#include <stdint.h>

// One interrupt producer and one foreground consumer, on the same CPU.
// Producer publishes write only after the tagged byte. Only the consumer
// advances read. Unsigned subtraction also works across a counter wrap.
enum { Ps2Capacity=1024, Ps2Aux=0x100 };
typedef struct {
    volatile uint16_t entries[Ps2Capacity];
    volatile uint32_t read,write,lost,pendingReset;
} Ps2Queue;

static inline void ps2_enqueue(Ps2Queue* q,uint8_t status,uint8_t byte) {
    const uint32_t w=q->write;
    if ((status&0xc0) || q->pendingReset || w-q->read>=Ps2Capacity) {
        ++q->lost;
        q->pendingReset=1;
        return;
    }
    q->entries[w%Ps2Capacity]=(uint16_t)(byte|((status&0x20)?Ps2Aux:0));
    q->write=w+1;
}
static inline int ps2_pending(const Ps2Queue* q) {
    return q->pendingReset || q->read!=q->write;
}
static inline int ps2_pop(Ps2Queue* q,int auxOnly) {
    const uint32_t r=q->read;
    if (q->pendingReset || r==q->write) return -1;
    const int entry=q->entries[r%Ps2Capacity];
    if (auxOnly && !(entry&Ps2Aux)) return -1;
    q->read=r+1;
    return entry;
}
// Called with IRQs masked after a stream gap. Do not keep a partial packet,
// a stale key modifier, or pointer capture after dropping a release byte.
static inline void ps2_discard(Ps2Queue* q) {
    q->read=q->write;
    q->pendingReset=0;
}
