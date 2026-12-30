#include "core/gdi_api.h"

static const Display* device;
static void paint(GdiRect r,unsigned rgb) {device->fill(r.x,r.y,r.w,r.h,rgb);}
static void cursor_shape(unsigned shape) {
    if (device->cursorShape) device->cursorShape(shape);
}
static int target(unsigned plane) {
    return device->target && device->blit ? device->target(plane) : plane==SURFACE_SCREEN;
}
static int blit(unsigned plane,int x,int y,int w,int h,int dx,int dy) {
    return device->blit && device->blit(plane,x,y,w,h,dx,dy);
}
static void drop_window(unsigned plane) {if(device->dropWindow)device->dropWindow(plane);}
static void line(int x,int y,int x2,int y2,unsigned rgb) {
    // Keep deltas bounded even for callers with invalid coordinates.
    if (x< -16384 || x>16384 || y< -16384 || y>16384 ||
        x2< -16384 || x2>16384 || y2< -16384 || y2>16384) return;
    int dx=x<x2?x2-x:x-x2,dy=y<y2?y-y2:y2-y;
    int sx=x<x2?1:-1,sy=y<y2?1:-1,error=dx+dy;
    for (;;) {
        device->fill(x,y,1,1,rgb);
        if (x==x2 && y==y2) break;
        int twice=error*2;
        if (twice>=dy) {error+=dy; x+=sx;}
        if (twice<=dx) {error+=dx; y+=sy;}
    }
}
static void render(int x,int y,int width,unsigned ink,const char* s,int utf8) {
    char buf[256];
    int n=0,limit=width/GUI_FONT_W;
    if (!s || limit<=0) return;
    if (limit>255) limit=255;
    while (*s && n<limit) {
        uint8_t c=(uint8_t)*s++;
        if (!utf8 || (c>=32 && c<127 && c!='~')) buf[n++]=(char)c;
        else {
            uint8_t g=device->glyph(c,(uint8_t)*s);
            if (g && *s) {buf[n++]=(char)g; ++s;}
            else {
                const char* hex="0123456789ABCDEF";
                if (n+3>limit) {buf[n++]='>'; break;}
                buf[n++]='~'; buf[n++]=hex[c>>4]; buf[n++]=hex[c&15];
            }
        }
    }
    if (*s && n) buf[n-1]='>';
    buf[n]=0;
    device->text(x,y,ink,buf);
}
static void caption(int x,int y,int w,unsigned ink,const char* s) {render(x,y,w,ink,s,0);}
static void label(int x,int y,int w,unsigned ink,const char* s) {render(x,y,w,ink,s,1);}
int gdi_backend_main(const Display* d,OsGdi* out) {
    if (!out || out->abi!=OS_GDI_ABI || out->bytes!=sizeof(*out) ||
        !d || !d->fill || !d->text || !d->glyph) return 0;
    device=d;
    const OsGdi api={OS_GDI_ABI,sizeof(OsGdi),d->fill,d->text,d->glyph,paint,line,caption,label,target,blit,cursor_shape,drop_window,d->prepareWindow};
    *out=api;
    return 1;
}
