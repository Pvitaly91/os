#pragma once
#include <stdint.h>
enum { GUI_FONT_W=9, GUI_FONT_H=14, GUI_FONT_GLYPH_BYTES=32, GUI_FONT_ATLAS_BYTES=256*GUI_FONT_GLYPH_BYTES };
static inline unsigned gui_coverage(const uint8_t* atlas,unsigned c,unsigned x,unsigned y) {
    unsigned n=y*GUI_FONT_W+x;
    return (atlas[c*GUI_FONT_GLYPH_BYTES+n/4]>>((n%4)*2))&3;
}
static inline unsigned gui_blend(unsigned bg,unsigned fg,unsigned a) {
    if(a==3)return fg;
    unsigned out=0;
    for(unsigned shift=0;shift<24;shift+=8)
        out|=(((((bg>>shift)&255)*(3-a)+((fg>>shift)&255)*a+1)/3)<<shift);
    return out;
}
