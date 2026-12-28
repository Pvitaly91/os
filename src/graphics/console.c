#include "graphics/console.h"
#include "graphics/raster.h"
#include <stddef.h>

enum {Columns=80, Rows=25};
static uint16_t cells[Columns*Rows],shown[Columns*Rows];
static ConsoleView view;
static int active,invalid;
static const unsigned palette[16]={
    0x0c1828,0x182c44,0x00aa00,0x45cfc0,0xaa0000,0xaa00aa,0xaa5500,0xc1d6ee,
    0x555555,0x5555ff,0x55ff55,0x60d9e8,0xff5555,0xff55ff,0xffcc60,0xf2f7ff
};
void console_view(const ConsoleView* v,int reset) {
    active=0;
    if (!v || v->x<0 || v->y<0 || v->cellWidth<=0 || v->cellHeight<=0 ||
        v->columns<1 || v->columns>Columns || v->rows<1 || v->rows>Rows ||
        v->firstColumn<0 || v->firstRow<0 ||
        v->firstColumn>Columns-v->columns || v->firstRow>Rows-v->rows) return;
    view=*v;
    if (reset) for (unsigned i=0;i<Columns*Rows;++i) cells[i]=0x1720;
    active=invalid=1;
}
void console_write(int x,int y,int n,unsigned attr,const char* data) {
    if (!active || x<0 || x>=Columns || y<0 || y>=Rows || !data) return;
    for (int i=0;i<n && x+i<Columns;++i) {
        unsigned ch=*data ? (unsigned char)*data++ : ' ';
        cells[y*Columns+x+i]=(uint16_t)((attr&255)<<8 | ch);
    }
}
void console_present(const uint8_t* font) {
    if (!active || !font) return;
    for (int y=0;y<view.rows;++y) for (int x=0;x<view.columns;++x) {
        int index=(y+view.firstRow)*Columns+x+view.firstColumn;
        unsigned c=cells[index];
        if (!invalid && c==shown[index]) continue;
        int px=view.x+x*view.cellWidth,py=view.y+y*view.cellHeight;
        unsigned fg=palette[(c>>8)&15],bg=palette[(c>>12)&7];
        raster_fill(px,py,view.cellWidth,view.cellHeight,bg);
        raster_glyph(px,py,view.cellWidth,view.cellHeight,fg,font+16*(c&255));
        shown[index]=(uint16_t)c;
    }
    invalid=0;
}
