#include "machine.h"
#include "io.h"

// 8 x 8 source rows, doubled vertically. U+0410..044F, then Ukrainian
// extensions and Yo. Keep the VGA box-drawing range free.
#include "graphics/cyrillic_font.h"
uint8_t cyrillic(uint8_t lead,uint8_t tail) {return encode_cyrillic(lead,tail);}
static uint8_t reg(uint16_t port, uint8_t index) {
    out8(port,index);
    return in8(port+1);
}
static void color(uint8_t idx,uint8_t r,uint8_t g,uint8_t b) {
    out8(0x3c8,idx);
    out8(0x3c9,r); out8(0x3c9,g); out8(0x3c9,b);
}
void font_init(void) {
    volatile uint8_t* plane=(volatile uint8_t*)0xa0000;
    uint8_t seq2=reg(0x3c4,2), seq4=reg(0x3c4,4);
    uint8_t gc4=reg(0x3ce,4), gc5=reg(0x3ce,5), gc6=reg(0x3ce,6);
    out16(0x3c4,0x0402); out16(0x3c4,0x0604);
    out16(0x3ce,0x0204); out16(0x3ce,0x0005); out16(0x3ce,0x0406);
    for (unsigned i=0; i<sizeof(rows)/sizeof(rows[0]); ++i) {
        for (unsigned y=0; y<16; ++y) plane[slot(i)*32+y]=rows[i][y/2];
    }
    out16(0x3ce,(uint16_t)((gc4<<8)|4)); out16(0x3ce,(uint16_t)((gc5<<8)|5));
    out16(0x3ce,(uint16_t)((gc6<<8)|6));
    out16(0x3c4,(uint16_t)((seq2<<8)|2)); out16(0x3c4,(uint16_t)((seq4<<8)|4));
    color(0,3,6,10); color(1,6,11,17); color(3,17,51,46); color(7,46,53,60);
    color(59,23,52,56); color(62,63,51,24); color(63,60,62,63);
}
