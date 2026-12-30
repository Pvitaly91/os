#pragma once
#include "core/display.h"

#define OS_GDI_ABI 2u
typedef struct GdiRect {
    int x,y,w,h;
#ifdef __cplusplus
    bool contains(int px,int py) const {
        return w>0 && h>0 && unsigned(px)-unsigned(x)<unsigned(w) && unsigned(py)-unsigned(y)<unsigned(h);
    }
#endif
} GdiRect;
typedef struct {
    uint32_t abi,bytes;
    void (*fill)(int,int,int,int,unsigned);
    void (*text)(int,int,unsigned,const char*); // encoded glyphs, 7px advance
    uint8_t (*glyph)(uint8_t,uint8_t);
    void (*paint)(GdiRect,unsigned);
    void (*line)(int,int,int,int,unsigned);
    void (*caption)(int,int,int,unsigned,const char*); // width in pixels
    void (*label)(int,int,int,unsigned,const char*);   // UTF-8, escapes unsupported bytes
    int (*target)(unsigned);
    int (*blit)(unsigned,int,int,int,int,int,int);
    void (*cursorShape)(unsigned);
    void (*dropWindow)(unsigned);
    int (*prepareWindow)(unsigned,int,int,unsigned,unsigned);
} OsGdi;
typedef int (*GdiStart)(const Display*,OsGdi*);
static inline int gdi_valid(const OsGdi* g) {
    return g && g->abi==OS_GDI_ABI && g->bytes==sizeof(*g) && g->fill && g->paint &&
           g->text && g->glyph && g->line && g->caption && g->label && g->target && g->blit && g->cursorShape;
}
#ifdef __cplusplus
extern "C"
#endif
int gdi_backend_main(const Display*,OsGdi*);
