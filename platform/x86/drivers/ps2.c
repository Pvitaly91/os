#include "ps2_mouse.h"
#include "ps2_queue.h"
#include "ps2_keyboard.h"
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
static int ready(void) { return mouse.wheelPending || ps2_pending(&queue); }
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
static int aux_command(uint8_t command){return put(0x64,0xd4)&&put(0x60,command)&&reply(0x20)==0xfa;}
static int wheel_setup(void){
    if(aux_command(0xf5)&&aux_command(0xf3)&&aux_command(200)&&aux_command(0xf3)&&aux_command(100)&&aux_command(0xf3)&&aux_command(80)&&aux_command(0xf2)){
        int id=reply(0x20);if(id==3||id==4){mouse.wheelMode=(unsigned)id;return 1;}if(id==0)return 1;
    }
    // Restore the documented default packet format when negotiation fails.
    return aux_command(0xf6);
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
    enabled=put(0x64,0xa8) && wheel_setup() && aux_command(0xf4);
    if (!interrupts->attach(1,receive)) return 0;
    if (enabled && !interrupts->attach(12,receive)) enabled=0;
    if (configure((uint8_t)(mode|1|(enabled ? 2 : 0x20)))) return 1;
    if (enabled) interrupts->detach(12,receive);
    interrupts->detach(1,receive);
    return 0;
}

static int read_event(Pointer* pointer,int block) {
    static Ps2Keyboard keyboard;
    for (;;) {
        if (block) interrupts->wait(ready);
        else if (!ready()) return 0;
        if (queue.pendingReset) {
            __asm cli
            ps2_discard(&queue);
            __asm sti
            ps2_keyboard_reset(&keyboard);
            mouse.used=0;mouse.wheelPending=0;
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
        if(mouse.wheelPending<0){++mouse.wheelPending;return K_SCROLL_UP;}
        if(mouse.wheelPending>0){--mouse.wheelPending;return K_SCROLL_DOWN;}
        const int entry=ps2_pop(&queue,0);
        if (entry<0) continue;
        const uint8_t code=(uint8_t)entry;
        if (entry&Ps2Aux) {
            if (enabled && ps2_event(&mouse,code,pointer,try_aux)) { if(pointer) pointer->buttons |= (keyboard.ctrl?PointerCtrl:0) | (keyboard.shift?PointerShift:0); return K_POINTER; }
            continue;
        }
        const int key=ps2_key(&keyboard,code);if(key)return key;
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
