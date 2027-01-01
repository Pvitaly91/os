#include "graphics/raster.h"
#include <stddef.h>

static Framebuffer fb;
static volatile uint8_t* front;
static uint8_t* backing;
static const OsMemory* owner;
static uint8_t* extra[SURFACE_LAST_WINDOW-SURFACE_WINDOW];
static const OsMemory* extraOwner[SURFACE_LAST_WINDOW-SURFACE_WINDOW];
enum { CursorW=15, CursorH=16 };
static unsigned saved[CursorH][CursorW];
static int ox,oy,visible;
static unsigned shape;
typedef struct {
    const uint32_t* pixels;
    int x,y;
    unsigned w,h;
} ClientSource;
static ClientSource clients[SURFACE_LAST_WINDOW-SURFACE_WINDOW+1];
typedef struct {
    uint8_t* pixels;
    const OsMemory* memory;
    int x,y;
    unsigned w,h;
} CompactPlane;
static CompactPlane compact[WINDOW_CAPACITY];
static uint8_t* compactBackground;
static const OsMemory* backgroundMemory;
static unsigned activePlane;
static int originX,originY;
static unsigned drawW,drawH,drawPitch;
static void screen_target(void){
    fb.pixels=front;activePlane=SURFACE_SCREEN;
    originX=originY=0;drawW=fb.mode.width;drawH=fb.mode.height;drawPitch=fb.pitch;
}

int raster_bind(const Framebuffer* f) {
    if (!f || !f->pixels || !f->mode.width || !f->mode.height ||
        f->mode.width>16384 || f->mode.height>16384 || !f->pitch) return 0;
    const unsigned bpp=f->mode.format==PIXEL_XRGB8888 ? 4 : f->mode.format==PIXEL_RGB332 ? 1 : 0;
    if (!bpp || f->pitch<f->mode.width*bpp || f->mode.height>f->capacity/f->pitch ||
        ((f->pitch | (size_t)f->pixels)&(bpp-1))) return 0;
    raster_release();
    fb=*f;
    front=f->pixels;
    screen_target();
    shape=CURSOR_ARROW;
    visible=0;
    return 1;
}
void raster_release(void) {
    for(unsigned i=SURFACE_WINDOW;i<=SURFACE_LAST_WINDOW;++i) raster_drop_window(i);
    if (backing) owner->release(backing);
    if(compactBackground)backgroundMemory->release(compactBackground);
    compactBackground=NULL;backgroundMemory=NULL;
    backing=NULL;
    owner=NULL;
    visible=0;
    fb.pixels=NULL;
    front=NULL;
}
int raster_prepare_window(unsigned plane,int x,int y,unsigned w,unsigned h,const OsMemory* memory){
    if(!front || visible || fb.mode.format!=PIXEL_XRGB8888 || plane<SURFACE_WINDOW || plane>SURFACE_LAST_WINDOW ||
       !w || !h || w>fb.mode.width || h>fb.mode.height || x<-(int)fb.mode.width || x>=(int)fb.mode.width ||
       y<-(int)fb.mode.height || y>=(int)fb.mode.height || !memory || !memory->allocate || !memory->release)return 0;
    // Preserve the tiny-RAM direct UI rather than leaving it without heap.
    const unsigned bytes=fb.pitch*fb.mode.height;
    // Tiny-RAM systems may still have ample dedicated VRAM. Retain the
    // existing VRAM-only planes in that case; never reserve system RAM.
    if(memory->stats){
        MemoryStats s={0};memory->stats(&s);
        if(s.totalKiB<8192 && plane<fb.capacity/bytes){
            CompactPlane* c=&compact[plane-SURFACE_WINDOW];
            ClientSource* client=&clients[plane-SURFACE_WINDOW];
            if(client->pixels){client->x+=x-c->x;client->y+=y-c->y;}
            c->x=x;c->y=y;c->w=w;c->h=h;return 1;
        }
        if(s.totalKiB<4096)return 0;
    }
    int newBackground=0;
    if(fb.capacity/bytes<2 && !compactBackground && !backing){
        compactBackground=(uint8_t*)memory->allocate(bytes);
        if(!compactBackground)return 0;
        backgroundMemory=memory;newBackground=1;
    }
    CompactPlane* c=&compact[plane-SURFACE_WINDOW];
    if(!c->pixels || c->w!=w || c->h!=h){
        uint8_t* p=(uint8_t*)memory->allocate(w*h*4);
        if(!p){if(newBackground){memory->release(compactBackground);compactBackground=NULL;backgroundMemory=NULL;}return 0;}
        raster_clear_client(plane,0);
        if(c->pixels){if(activePlane==plane)screen_target();c->memory->release(c->pixels);}
        c->pixels=p;c->memory=memory;c->w=w;c->h=h;
    }else if(c->x!=x || c->y!=y){
        ClientSource* s=&clients[plane-SURFACE_WINDOW];
        if(s->pixels){s->x+=x-c->x;s->y+=y-c->y;}
    }
    c->x=x;c->y=y;
    return 1;
}
// Extra windows use VRAM first, then an individually allocated RAM plane.
int raster_cache_window(unsigned plane,const OsMemory* memory) {
    if(plane==SURFACE_WINDOW)return raster_cache(memory);
    if(!front || fb.mode.format!=PIXEL_XRGB8888 || plane<=SURFACE_WINDOW || plane>SURFACE_LAST_WINDOW)return 0;
    const unsigned bytes=fb.pitch*fb.mode.height,i=plane-SURFACE_WINDOW-1;
    if(plane<fb.capacity/bytes || extra[i])return 1;
    if(!memory || !memory->allocate || !memory->release)return 0;
    extra[i]=(uint8_t*)memory->allocate(bytes);
    if(!extra[i])return 0;
    extraOwner[i]=memory; return 1;
}
void raster_drop_window(unsigned plane) {
    if(plane<SURFACE_WINDOW || plane>SURFACE_LAST_WINDOW)return;
    raster_clear_client(plane,0);
    CompactPlane* c=&compact[plane-SURFACE_WINDOW];
    if(activePlane==plane)screen_target();if(c->pixels)c->memory->release(c->pixels);*c=(CompactPlane){0};
    if(plane==SURFACE_WINDOW)return;
    unsigned i=plane-SURFACE_WINDOW-1;
    if(extra[i]) {
        if(fb.pixels==extra[i])fb.pixels=front;
        extraOwner[i]->release(extra[i]); extra[i]=NULL; extraOwner[i]=NULL;
    }
}
// A window needs two off-screen planes. Use complete planes in the linear
// aperture first, then allocate only the missing ones on first use.
int raster_cache(const OsMemory* memory) {
    if (!front || fb.mode.format!=PIXEL_XRGB8888) return 0;
    const unsigned bytes=fb.pitch*fb.mode.height, planes=fb.capacity/bytes;
    if (planes>=3 || backing) return 1;
    if (!memory || !memory->allocate || !memory->release || bytes>UINT32_MAX/(3-planes)) return 0;
    backing=(uint8_t*)memory->allocate(bytes*(3-planes));
    if (!backing) return 0;
    owner=memory;
    return 1;
}
static volatile uint8_t* plane_address(unsigned plane) {
    if (!front || plane>SURFACE_LAST_WINDOW) return NULL;
    if (plane==SURFACE_SCREEN) return front;
    if(plane>=SURFACE_WINDOW && compact[plane-SURFACE_WINDOW].pixels)return compact[plane-SURFACE_WINDOW].pixels;
    if(plane==SURFACE_BACKGROUND && compactBackground)return compactBackground;
    unsigned bytes=fb.pitch*fb.mode.height;
    const unsigned planes=fb.capacity/bytes;
    if(plane==SURFACE_BACKGROUND && fb.mode.format==PIXEL_XRGB8888 && planes>=2)return front+bytes;
    if(plane>SURFACE_WINDOW) {
        if(fb.mode.format!=PIXEL_XRGB8888)return NULL;
        return plane<planes?front+plane*bytes:extra[plane-SURFACE_WINDOW-1];
    }
    if (fb.mode.format!=PIXEL_XRGB8888 || (planes<3 && !backing)) return NULL;
    return plane<planes ? front+plane*bytes : backing+(plane-planes)*bytes;
}
int raster_target(unsigned plane) {
    volatile uint8_t* base=plane_address(plane);
    if (!base || visible) return 0;
    screen_target();fb.pixels=base;activePlane=plane;
    if(plane>=SURFACE_WINDOW && compact[plane-SURFACE_WINDOW].w){
        const CompactPlane* c=&compact[plane-SURFACE_WINDOW];
        originX=c->x;originY=c->y;drawW=c->w;drawH=c->h;drawPitch=c->pixels?c->w*4:fb.pitch;
    }
    return 1;
}
static int plane_bounds(unsigned plane,int x,int y,unsigned w,unsigned h){
    if(plane>=SURFACE_WINDOW && plane<=SURFACE_LAST_WINDOW && compact[plane-SURFACE_WINDOW].w){
        const CompactPlane* c=&compact[plane-SURFACE_WINDOW];
        return w<=c->w && h<=c->h && (unsigned)(x-c->x)<=c->w-w && (unsigned)(y-c->y)<=c->h-h;
    }
    return w<=fb.mode.width && h<=fb.mode.height && (unsigned)x<=fb.mode.width-w && (unsigned)y<=fb.mode.height-h;
}
static unsigned plane_pitch(unsigned plane){
    return plane>=SURFACE_WINDOW && compact[plane-SURFACE_WINDOW].pixels?compact[plane-SURFACE_WINDOW].w*4:fb.pitch;
}
static volatile uint32_t* plane_row(unsigned plane,volatile uint8_t* base,int x,int y){
    if(plane>=SURFACE_WINDOW && compact[plane-SURFACE_WINDOW].w){
        const CompactPlane* c=&compact[plane-SURFACE_WINDOW];x-=c->x;y-=c->y;
    }
    return (volatile uint32_t*)(base+y*plane_pitch(plane))+x;
}
int raster_upload_stride(int x,int y,unsigned w,unsigned h,const uint32_t* pixels,unsigned stride) {
    if (!pixels || !fb.pixels || fb.pixels==front || visible || fb.mode.format!=PIXEL_XRGB8888 ||
        !w || !h || stride<w || stride>16384 || w>fb.mode.width || h>fb.mode.height ||
        !plane_bounds(activePlane,x,y,w,h)) return 0;
    for (unsigned row=0;row<h;++row) {
        volatile uint32_t* dst=plane_row(activePlane,fb.pixels,x,y+row);
        const uint32_t* src=pixels+row*stride;
        for (unsigned col=0;col<w;++col) dst[col]=src[col] & 0xffffffu;
    }
    return 1;
}
int raster_upload(int x,int y,unsigned w,unsigned h,const uint32_t* pixels) {
    return raster_upload_stride(x,y,w,h,pixels,w);
}
int raster_present_client(int x,int y,unsigned w,unsigned h,const uint32_t* pixels,unsigned stride) {
    if(!front || visible || !pixels || ((size_t)pixels&3) || fb.mode.format!=PIXEL_XRGB8888 ||
       !w || !h || stride<w || stride>16384 || w>fb.mode.width || h>fb.mode.height ||
       (unsigned)x>fb.mode.width-w || (unsigned)y>fb.mode.height-h)return 0;
    for(unsigned j=0;j<h;++j) {
        volatile uint32_t* dst=(volatile uint32_t*)(front+(y+j)*fb.pitch)+x;
        const volatile uint32_t* src=pixels+j*stride;
        for(unsigned i=0;i<w;++i)dst[i]=src[i]&0xffffffu;
    }
    return 1;
}
int raster_bind_client(unsigned plane,int x,int y,unsigned w,unsigned h,const uint32_t* pixels) {
    if(plane<SURFACE_WINDOW || plane>SURFACE_LAST_WINDOW || !pixels || ((size_t)pixels&3) ||
       !plane_address(plane) || fb.mode.format!=PIXEL_XRGB8888 || !w || !h ||
       !plane_bounds(plane,x,y,w,h))return 0;
    ClientSource c={pixels,x,y,w,h};
    clients[plane-SURFACE_WINDOW]=c;return 1;
}
void raster_clear_client(unsigned plane,int preserve) {
    if(plane<SURFACE_WINDOW || plane>SURFACE_LAST_WINDOW)return;
    ClientSource* c=&clients[plane-SURFACE_WINDOW];
    // Materialize only on explicit transition back to the legacy path.
    if(preserve && c->pixels) {
        volatile uint8_t* base=plane_address(plane);
        if(base && plane_bounds(plane,c->x,c->y,c->w,c->h))for(unsigned y=0;y<c->h;++y) {
            volatile uint32_t* dst=plane_row(plane,base,c->x,c->y+y);
            const uint32_t* src=c->pixels+y*c->w;
            for(unsigned x=0;x<c->w;++x)dst[x]=src[x]&0xffffffu;
        }
    }
    c->pixels=NULL;
}
static void copy_span(volatile uint32_t* d,const volatile uint32_t* s,int w) {
    int x=0;
    for (;x+8<=w;x+=8) {
        d[x]=s[x]; d[x+1]=s[x+1]; d[x+2]=s[x+2]; d[x+3]=s[x+3];
        d[x+4]=s[x+4]; d[x+5]=s[x+5]; d[x+6]=s[x+6]; d[x+7]=s[x+7];
    }
    for (;x<w;++x) d[x]=s[x];
}
int raster_blit(unsigned plane,int sx,int sy,int w,int h,int dx,int dy) {
    volatile uint8_t* base=plane_address(plane);
    // Only the supervisor can capture the finished screen into the retained
    // desktop plane. Ordinary surface composition still targets the screen.
    volatile uint8_t* dest=plane==SURFACE_SCREEN?plane_address(SURFACE_BACKGROUND):front;
    if (!base || !dest || (plane==SURFACE_SCREEN && fb.pixels!=dest) || visible || w<=0 || h<=0 || (unsigned)w>fb.mode.width || (unsigned)h>fb.mode.height ||
        !plane_bounds(plane,sx,sy,w,h) || (unsigned)dx>fb.mode.width-w ||
        (unsigned)dy>fb.mode.height-h) return 0;
    const ClientSource* c=plane>=SURFACE_WINDOW?&clients[plane-SURFACE_WINDOW]:NULL;
    int left=0,right=0;
    if(c && c->pixels) {
        left=(int)c->x>sx?(int)c->x-sx:0;
        right=c->x+(int)c->w-sx;
        if(right>w)right=w;
    }
    for (int y=0;y<h;++y) {
        const volatile uint32_t* s=plane_row(plane,base,sx,sy+y);
        volatile uint32_t* d=(volatile uint32_t*)(dest+(dy+y)*fb.pitch)+dx;
        if(c && right>left && (unsigned)(sy+y-c->y)<c->h) {
            const volatile uint32_t* src=c->pixels+(unsigned)(sy+y-c->y)*c->w+(sx+left-c->x);
            copy_span(d,s,left);
            for(int x=left;x<right;++x)d[x]=src[x-left]&0xffffffu;
            copy_span(d+right,s+right,w-right);
        } else copy_span(d,s,w);
    }
    return 1;
}
static unsigned native(unsigned rgb) {
    if (fb.mode.format==PIXEL_XRGB8888) return rgb & 0xffffffu;
    return ((rgb>>16)&0xe0)|((rgb>>11)&0x1c)|((rgb>>6)&3);
}
static unsigned read_pixel(int x,int y) {
    x-=originX;y-=originY;
    if((unsigned)x>=drawW || (unsigned)y>=drawH)return 0;
    volatile uint8_t* row=fb.pixels+y*drawPitch;
    if (fb.mode.format==PIXEL_XRGB8888) return ((volatile uint32_t*)row)[x];
    return row[x];
}
static void pixel(int x,int y,unsigned value) {
    x-=originX;y-=originY;
    if((unsigned)x>=drawW || (unsigned)y>=drawH)return;
    volatile uint8_t* row=fb.pixels+y*drawPitch;
    if (fb.mode.format==PIXEL_XRGB8888) ((volatile uint32_t*)row)[x]=value;
    else row[x]=(uint8_t)value;
}
void raster_fill(int x,int y,int w,int h,unsigned rgb) {
    x-=originX;y-=originY;
    if (!fb.pixels || w<=0 || h<=0 || x>=(int)drawW || y>=(int)drawH) return;
    if (x<0) { w+=x; x=0; }
    if (y<0) { h+=y; y=0; }
    if (w<=0 || h<=0) return;
    if (w>(int)drawW-x) w=(int)drawW-x;
    if (h>(int)drawH-y) h=(int)drawH-y;
    unsigned color=native(rgb);
    for (int j=0;j<h;++j) {
        volatile uint8_t* row=fb.pixels+(y+j)*drawPitch;
        if (fb.mode.format==PIXEL_XRGB8888) {
            volatile uint32_t* p=(volatile uint32_t*)row+x;
            for (int i=0;i<w;++i) p[i]=color;
        } else {
            for (int i=0;i<w;++i) row[x+i]=(uint8_t)color;
        }
    }
}

// Native-pixel GUI font, independent of the BIOS text font.
#include "graphics/gui_font.h"
void raster_window_font(uint8_t* out,const uint8_t* glyphs) {
    (void)glyphs;
    for(unsigned c=0;c<256;++c)for(unsigned n=0;n<GUI_FONT_GLYPH_BYTES;++n)*out++=gui_font[c][n];
}
void raster_text(int x,int y,unsigned rgb,const char* s) {
    if (!fb.pixels || !s || y<=originY-GUI_FONT_H || y>=originY+(int)drawH) return;
    unsigned color=native(rgb);
    while (*s && x<originX+(int)drawW) {
        unsigned c=(uint8_t)*s++;
        for (int j=0;j<GUI_FONT_H;++j) if ((unsigned)(y+j-originY)<drawH) {
            for (int k=0;k<GUI_FONT_W;++k) if ((unsigned)(x+k-originX)<drawW){
                unsigned a=gui_coverage(&gui_font[0][0],c,k,j);
                if(a && fb.mode.format==PIXEL_XRGB8888)pixel(x+k,y+j,gui_blend(read_pixel(x+k,y+j),color,a));
                else if(a>=2)pixel(x+k,y+j,color);
            }
        }
        x+=GUI_FONT_W;
    }
}
// Scale an 8x16 glyph, preserving strokes when fitting a small viewport.
void raster_glyph(int x,int y,int w,int h,unsigned rgb,const uint8_t* glyph) {
    if (!fb.pixels || !glyph || w<=0 || w>16 || h<=0 || h>32) return;
    unsigned color=native(rgb);
    for (int j=0;j<h;++j) {
        if ((unsigned)(y+j-originY)>=drawH) continue;
        int start=j*16/h,end=(j+1)*16/h;
        unsigned row=glyph[start];
        for (int k=start+1;k<end;++k) row|=glyph[k];
        for (int i=0;i<w;++i) {
            if ((unsigned)(x+i-originX)>=drawW) continue;
            int first=i*8/w,last=(i+1)*8/w;
            unsigned bits=128u>>first;
            for (int k=first+1;k<last;++k) bits|=128u>>k;
            if (row&bits) pixel(x+i,y+j,color);
        }
    }
}
void raster_cursor_shape(unsigned style) {
    shape=style<=CURSOR_NESW?style:CURSOR_ARROW;
}
static char cursor_pixel(int x,int y) {
    static const char arrow[CursorH][CursorW+1]={
        "#","##","#.#","#..#","#...#","#....#","#.....#","#......#",
        "#.......#","#........#","#.....#####","#..##..#","#.# #..#",
        "##   #..#","#    #..#","      ##"
    };
    static const char horizontal[CursorH][CursorW+1]={
        "","","","    #     #","   ##     ##","  #.#     #.#",
        " #..#######..#","#.............#"," #..#######..#",
        "  #.#     #.#","   ##     ##","    #     #"
    };
    static const char diagonal[CursorH][CursorW+1]={
        "#######","#....#","#...#","#....#","#.#...#","## #...#","#   #...#",
        "     #...#","      #...#   #","       #...# ##","        #...#.#",
        "         #....#","          #...#","         #....#","        #######"
    };
    if (shape==CURSOR_ARROW) return arrow[y][x];
    if (y>=15) return 0;
    if (shape==CURSOR_EW) return horizontal[y][x];
    if (shape==CURSOR_NS) return horizontal[x][y];
    return diagonal[y][shape==CURSOR_NESW?14-x:x];
}
void raster_cursor(int x,int y) {
    if (!fb.pixels) return;
    if (visible) {
        for (int j=0;j<CursorH;++j) if ((unsigned)(oy+j)<fb.mode.height)
            for (int i=0;i<CursorW;++i) if ((unsigned)(ox+i)<fb.mode.width)
                pixel(ox+i,oy+j,saved[j][i]);
        visible=0;
    }
    if ((unsigned)x>=fb.mode.width || (unsigned)y>=fb.mode.height) return;
    // Resize arrows have a centered hot spot, including at the screen edge.
    if (shape!=CURSOR_ARROW) {x-=7; y-=7;}
    for (int j=0;j<CursorH;++j) if ((unsigned)(y+j)<fb.mode.height)
        for (int i=0;i<CursorW;++i) if ((unsigned)(x+i)<fb.mode.width) {
            saved[j][i]=read_pixel(x+i,y+j);
            char c=cursor_pixel(i,j);
            if (c=='#' || c=='.') pixel(x+i,y+j,native(c=='#' ? 0x081620u : 0xffffffu));
        }
    ox=x; oy=y; visible=1;
}
