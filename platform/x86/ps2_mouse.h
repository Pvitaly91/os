#pragma once
#include "core/devices.h"

typedef struct {
    uint8_t bytes[4];
    unsigned used,buttons,wheelMode;
    int wheelPending;
} Ps2Mouse;

// Return one complete packet. A change in the button mask must remain a
// separate event, so pointer capture starts and ends at the right position.
static inline int ps2_byte(Ps2Mouse* m,uint8_t b,Pointer* p) {
    if (!m->used && !(b&8)) return 0;
    m->bytes[m->used++]=b;
    if (m->used<(m->wheelMode?4u:3u)) return 0;
    m->used=0;
    uint8_t flags=m->bytes[0];
    if (flags&0xc0) return 0;
    m->buttons=flags&7;
    if(m->wheelMode){
        const unsigned z=m->bytes[3];
        m->wheelPending+=m->wheelMode==4?(int)(z&7)-(int)(z&8):(int)z-((z&128)?256:0);
    }
    if (!p) return 0;
    p->dx=m->bytes[1]-((flags&16)?256:0);
    p->dy=((flags&32)?256:0)-m->bytes[2];
    p->buttons=m->buttons;
    return 1;
}

// Drain only already queued motion while dragging. Never wait for another
// packet or consume keyboard data. A partial packet stays in the decoder.
static inline int ps2_event(Ps2Mouse* m,uint8_t b,Pointer* p,int (*tryAux)(void)) {
    unsigned previous=m->buttons;
    if (!ps2_byte(m,b,p)) return 0;
    if (m->wheelPending || !(previous&1) || p->buttons!=previous) return 1;
    for (unsigned i=0;i<21;++i) {
        int byte=tryAux();
        if (byte<0) break;
        Pointer next;
        if (ps2_byte(m,(uint8_t)byte,&next)) {
            p->dx+=next.dx;
            p->dy+=next.dy;
            if(m->wheelPending)break;
        } else if (m->used==1 && (m->bytes[0]&7)!=previous) break;
    }
    return 1;
}
