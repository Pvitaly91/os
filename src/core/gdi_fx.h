#pragma once
#include "core/gdi_api.h"
#include "core/uifx.h"

// Optional, process-local drawing operations. No pointers cross the syscall
// boundary. These functions return zero when no retained surface is bound.
typedef struct {
    int (*mask)(GdiRect,const uint8_t*,unsigned stride,unsigned bytes,unsigned rgb);
    int (*rounded)(int x,int y,int w,int h,unsigned rgb);
    int (*icon)(int x,int y,unsigned id,unsigned size,unsigned rgb);
    unsigned (*ease)(unsigned elapsed,unsigned duration);
} GdiDecor;
static inline int gdi_decor_valid(const GdiDecor* d) {
    return d && d->mask && d->rounded && d->icon && d->ease;
}
static inline unsigned gdi_mix(unsigned bg,unsigned fg,unsigned opacity) {
    if(!opacity)return bg;
    if(opacity>=255)return fg;
    unsigned out=0;
    for(unsigned shift=0;shift<24;shift+=8)
        out|=((((bg>>shift)&255)*(255-opacity)+((fg>>shift)&255)*opacity+127)/255)<<shift;
    return out;
}
