#include "ps2_mouse.h"
#include "ps2_queue.h"
#include "io.h"

static const OsInterrupts* interrupts;
static Ps2Queue queue;
static int enabled;
static Ps2Mouse mouse;

static void receive(void) {
    // IRQ1 and IRQ12 share i8042. Tag by the status of the actual byte.
    const uint8_t status=in8(0x64);
    if (status&1) ps2_enqueue(&queue,status,in8(0x60));
}
static int ready(void) { return ps2_pending(&queue); }
static int try_aux(void) {
    const int entry=ps2_pop(&queue,1);
    return entry<0 ? -1 : entry&255;
}

// Only the initialization handshake polls the controller. Keep it bounded
// even when the auxiliary port is absent or the device never acknowledges.
static int put(uint16_t port,uint8_t byte) {
    for (unsigned n=0;n<10000;++n) if (!(in8(0x64)&2)) {
        out8(port,byte);
        return 1;
    }
    return 0;
}
static int configure(uint8_t mode) {
    return put(0x64,0x60) && put(0x60,mode);
}
static int reply(int aux) {
    for (unsigned n=0;n<10000;++n) {
        const uint8_t status=in8(0x64);
        if (!(status&1)) continue;
        const uint8_t byte=in8(0x60);
        if ((status&0x20)==aux && !(status&0xc0)) return byte;
        ps2_enqueue(&queue,status,byte);
    }
    return -1;
}
static int initialize(void) {
    // Stop both devices before reading the controller configuration so
    // pending scan codes cannot be mistaken for the command byte.
    if (!put(0x64,0xad) || !put(0x64,0xa7)) return 0;
    for (unsigned n=0;n<64 && (in8(0x64)&1);++n) receive();
    if ((in8(0x64)&1) || !put(0x64,0x20)) return 0;
    int config=reply(0);
    if (config<0) return 0;
    uint8_t mode=(uint8_t)((config&~0x33)|0x40); // translated set 1
    if (!configure((uint8_t)(mode|0x30))) return 0;
    enabled=put(0x64,0xa8) && put(0x64,0xd4) && put(0x60,0xf4) && reply(0x20)==0xfa;
    if (!interrupts->attach(1,receive)) return 0;
    if (enabled && !interrupts->attach(12,receive)) enabled=0;
    if (configure((uint8_t)(mode|1|(enabled ? 2 : 0x20)))) return 1;
    if (enabled) interrupts->detach(12,receive);
    interrupts->detach(1,receive);
    return 0;
}

static int read_event(Pointer* pointer,int block) {
    static const char plain[] = "\0\0" "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'"
                                "\x60\0\\zxcvbnm,./\0*\0 ";
    static const char shifted[] = "\0\0!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\""
                                  "~\0|ZXCVBNM<>?\0*\0 ";
    static unsigned shift;
    for (;;) {
        if (block) interrupts->wait(ready);
        else if (!ready()) return 0;
        if (queue.pendingReset) {
            __asm cli
            ps2_discard(&queue);
            __asm sti
            shift=0;
            mouse.used=0;
            if (mouse.buttons) {
                mouse.buttons=0;
                if (pointer) {
                    pointer->dx=pointer->dy=0;
                    pointer->buttons=0;
                    return K_POINTER;
                }
            }
            continue;
        }
        const int entry=ps2_pop(&queue,0);
        if (entry<0) continue;
        const uint8_t code=(uint8_t)entry;
        if (entry&Ps2Aux) {
            if (enabled && ps2_event(&mouse,code,pointer,try_aux)) return K_POINTER;
            continue;
        }
        if (code == 0x2a || code == 0x36) { shift |= code == 0x2a ? 1u : 2u; continue; }
        if (code == 0xaa || code == 0xb6) { shift &= code == 0xaa ? 2u : 1u; continue; }
        if (code & 0x80) continue;
        switch (code) {
        case 1: return K_ESC;
        case 14: return K_BACK;
        case 15: return K_TAB;
        case 28: return K_ENTER;
        case 0x3b: return K_F1;
        case 0x47: return K_HOME;
        case 0x4f: return K_END;
        case 0x49: return K_PAGEUP;
        case 0x51: return K_PAGEDOWN;
        case 0x52: return K_INSERT;
        case 0x53: return K_DELETE;
        case 0x3c: return K_F2;
        case 0x3d: return K_F3;
        case 0x3e: return K_F4;
        case 0x3f: return K_F5;
        case 0x40: return K_F6;
        case 0x41: return K_F7;
        case 0x42: return K_F8;
        case 0x43: return K_F9;
        case 0x44: return K_F10;
        case 0x57: return K_F11;
        case 0x58: return K_F12;
        case 0x48: return K_UP;
        case 0x50: return K_DOWN;
        case 0x4b: return K_LEFT;
        case 0x4d: return K_RIGHT;
        default: if (code < sizeof(plain) && plain[code])
                     return shift ? shifted[code] : plain[code];
        }
    }
}

static int next_event(Pointer* p) {return read_event(p,1);}
static int poll_event(Pointer* p) {return read_event(p,0);}
int driver_main(Devices* d) {
    if (!accepts_devices(d)) return DRIVER_ERROR;
    interrupts=d->interrupts;
    if (!interrupts || !interrupts->attach || !interrupts->detach ||
        !interrupts->wait || !initialize()) return DRIVER_ERROR;
    d->input.dropped=&queue.lost;
    d->input.mouse=enabled;
    d->input.next=next_event;
    d->input.poll=poll_event;
    d->input.ready=ready;
    return DRIVER_READY;
}
