#include "core/user_gdi.h"
#include "graphics/gui_font.h"
#include "graphics/cyrillic_font.h"
#include <stddef.h>

// All mutable state lives in the caller's private library data pages.
static GdiHost host;
static GdiRect bounds;
static GdiSurface canvas;
static int originX,originY;
static GdiRect dirty;
static const uint8_t* atlas;
static const UiFx* effects;

static int clip(GdiRect r) {
    if(r.x< -16384 || r.y< -16384 || r.w<0 || r.h<0 || r.x>32768 || r.y>32768 ||
       r.w>16384 || r.h>16384)return 0;
    if(canvas.pixels && (r.x<originX || r.y<originY || r.x+r.w>originX+(int)canvas.width || r.y+r.h>originY+(int)canvas.height))return 0;
    if(!canvas.pixels && !host.fill && (r.w || r.h))return 0;
    bounds=r;return 1;
}
static int surface_at(const GdiSurface* s,int x,int y) {
    if(!s) {
        GdiSurface empty={0};GdiRect rect={0};canvas=empty;bounds=dirty=rect;originX=originY=0;return 1;
    }
    if(!s->pixels || ((size_t)s->pixels&3) || !s->width || !s->height ||
       s->width>16384 || s->height>16384 || s->stride<s->width ||
       s->capacity>UINT32_MAX/4 || s->height>s->capacity/s->stride || x< -16384 || y< -16384 || x>16384 || y>16384)return 0;
    canvas=*s;originX=x;originY=y;
    {GdiRect rect={x,y,(int)s->width,(int)s->height},empty={0};bounds=rect;dirty=empty;}
    return 1;
}
static int surface(const GdiSurface* s){return surface_at(s,0,0);}
static int font_rows(const uint8_t* rows,uint32_t bytes){if((rows && bytes!=GUI_FONT_ATLAS_BYTES)||(!rows && bytes))return 0;atlas=rows;return 1;}
static int damage(GdiRect* out){if(!out || !dirty.w || !dirty.h)return 0;*out=dirty;{GdiRect empty={0};dirty=empty;}return 1;}
static void mark(int x,int y,int w,int h){
    x-=originX;y-=originY;
    if(!dirty.w){GdiRect r={x,y,w,h};dirty=r;return;}
    int r=dirty.x+dirty.w,b=dirty.y+dirty.h;
    if(x+w>r)r=x+w;if(y+h>b)b=y+h;
    if(x<dirty.x)dirty.x=x;if(y<dirty.y)dirty.y=y;
    dirty.w=r-dirty.x;dirty.h=b-dirty.y;
}
static int bounded(int v){return v>=-16384 && v<=32768;}
static void fill(int x,int y,int w,int h,unsigned rgb) {
    if(!bounded(x) || !bounded(y) || w<=0 || h<=0 || w>16384 || h>16384 ||
       rgb>0xffffff || !bounds.w || !bounds.h)return;
    int right=x+w,bottom=y+h;
    if(x<bounds.x)x=bounds.x;
    if(y<bounds.y)y=bounds.y;
    if(right>bounds.x+bounds.w)right=bounds.x+bounds.w;
    if(bottom>bounds.y+bounds.h)bottom=bounds.y+bounds.h;
    if(right<=x || bottom<=y)return;
    if(canvas.pixels){mark(x,y,right-x,bottom-y);for(int j=y;j<bottom;++j) {
        uint32_t* p=canvas.pixels+(unsigned)(j-originY)*canvas.stride+(unsigned)(x-originX);
        for(int i=x;i<right;++i)*p++=rgb;
    }} else if(host.fill)host.fill(x,y,right-x,bottom-y,rgb);
}
static void paint(GdiRect r,unsigned rgb){fill(r.x,r.y,r.w,r.h,rgb);}
static void line(int x,int y,int x2,int y2,unsigned rgb) {
    if(!bounded(x)||!bounded(y)||!bounded(x2)||!bounded(y2)||rgb>0xffffff)return;
    int dx=x<x2?x2-x:x-x2,dy=y<y2?y-y2:y2-y;
    if(!dy && dx<16384){fill(x<x2?x:x2,y,dx+1,1,rgb);return;}
    if(!dx && -dy<16384){fill(x,y<y2?y:y2,1,1-dy,rgb);return;}
    int sx=x<x2?1:-1,sy=y<y2?1:-1,error=dx+dy;
    for(;;) {
        fill(x,y,1,1,rgb);
        if(x==x2 && y==y2)break;
        int twice=error*2;
        if(twice>=dy){error+=dy;x+=sx;}
        if(twice<=dx){error+=dx;y+=sy;}
    }
}
// Clip before forming the address of either row. The mask and destination
// may have different strides and the canvas may have a negative origin.
static int mask(GdiRect r,const uint8_t* alpha,unsigned stride,unsigned bytes,unsigned rgb) {
    if(!canvas.pixels || !alpha || !bounded(r.x) || !bounded(r.y) ||
       r.w<1 || r.h<1 || r.w>16384 || r.h>16384 || stride<(unsigned)r.w ||
       bytes<(unsigned)r.w || (unsigned)(r.h-1)>(bytes-(unsigned)r.w)/stride || rgb>0xffffff)return 0;
    int left=r.x>bounds.x?r.x:bounds.x, top=r.y>bounds.y?r.y:bounds.y;
    int right=r.x+r.w, bottom=r.y+r.h;
    if(right>bounds.x+bounds.w)right=bounds.x+bounds.w;
    if(bottom>bounds.y+bounds.h)bottom=bounds.y+bounds.h;
    if(right<=left || bottom<=top)return 1;
    for(int y=top;y<bottom;++y){
        uint32_t* p=canvas.pixels+(unsigned)(y-originY)*canvas.stride+(unsigned)(left-originX);
        const uint8_t* a=alpha+(unsigned)(y-r.y)*stride+(unsigned)(left-r.x);
        for(int x=left;x<right;++x,++p,++a)if(*a)*p=gdi_mix(*p,rgb,*a);
    }
    mark(left,top,right-left,bottom-top);
    return 1;
}
static int rounded(int x,int y,int w,int h,unsigned rgb) {
    if(!canvas.pixels || !effects || !bounded(x) || !bounded(y) ||
       w<10 || h<10 || w>16384 || h>16384 || rgb>0xffffff)return 0;
    fill(x+5,y,w-10,h,rgb);fill(x,y+5,5,h-10,rgb);fill(x+w-5,y+5,5,h-10,rgb);
    uint8_t a[5][5];
    for(unsigned i=0;i<4;++i){
        for(unsigned j=0;j<5;++j)for(unsigned k=0;k<5;++k)
            a[j][k]=(uint8_t)effects->corner(i&1?4-k:k,i&2?4-j:j);
        GdiRect corner={x+(i&1?w-5:0),y+(i&2?h-5:0),5,5};
        mask(corner,&a[0][0],5,sizeof a,rgb);
    }
    return 1;
}
static int icon(int x,int y,unsigned id,unsigned size,unsigned rgb) {
    if(!canvas.pixels || !effects || (size<UIFX_ICON_MIN || size>UIFX_ICON_MAX))return 0;
    GdiRect r={x,y,(int)size,(int)size};
    return mask(r,effects->icon(id,size),size,size*size,rgb);
}
static void surface_text(int x,int y,unsigned rgb,const char* s) {
    if(effects){
        for(;*s;++s,x+=GUI_FONT_W){
            const uint8_t* a=effects->glyph((uint8_t)*s);
            GdiRect cell={x,y,GUI_FONT_W,GUI_FONT_H};
            mask(cell,a?a:effects->glyph('?'),GUI_FONT_W,GUI_FONT_W*GUI_FONT_H,rgb);
        }
        return;
    }
    const uint8_t* rows=atlas?atlas:&gui_font[0][0];
    int start=x;
    while(*s){unsigned c=(uint8_t)*s++;
        for(unsigned j=0;j<GUI_FONT_H;++j){
            uint32_t* p=canvas.pixels+(unsigned)(y-originY+j)*canvas.stride+(unsigned)(x-originX);
            for(unsigned k=0;k<GUI_FONT_W;++k){unsigned a=gui_coverage(rows,c,k,j);if(a)p[k]=gui_blend(p[k],rgb,a);}
        }
        x+=GUI_FONT_W;
    }
    if(x>start)mark(start,y,x-start,GUI_FONT_H);
}
static void render(int x,int y,int width,unsigned ink,const char* s,int utf8) {
    char buf[256];int n=0;
    const int enhanced=effects && canvas.pixels;
    if(!s || ink>0xffffff || width<=0 || !bounded(x) || !bounded(y) || x>=bounds.x+bounds.w || y>=bounds.y+bounds.h)return;
    if(enhanced){
        // Do not replace a half-visible glyph with a truncation marker.
        if(y+GUI_FONT_H<=bounds.y)return;
    }else{
        if(x<bounds.x || y<bounds.y || y>bounds.y+bounds.h-GUI_FONT_H)return;
        if(width>bounds.x+bounds.w-x)width=bounds.x+bounds.w-x;
    }
    int limit=width/GUI_FONT_W;if(limit>255)limit=255;
    if(limit<=0)return;
    while(*s && n<limit) {
        uint8_t c=(uint8_t)*s++;
        if(!utf8 || (c>=32 && c<127 && c!='~'))buf[n++]=(char)c;
        else if(enhanced && c==0xe2 && (uint8_t)s[0]==0x80 && (uint8_t)s[1]==0x99){
            buf[n++]=(char)0xfa;s+=2;
        }else {
            uint8_t g=encode_cyrillic(c,(uint8_t)*s);
            if(g && *s){buf[n++]=(char)g;++s;}
            else {
                const char* hex="0123456789ABCDEF";
                if(n+3>limit){buf[n++]='>';break;}
                buf[n++]='~';buf[n++]=hex[c>>4];buf[n++]=hex[c&15];
            }
        }
    }
    if(*s && n)buf[n-1]='>';
    buf[n]=0;
    if(canvas.pixels)surface_text(x,y,ink,buf);
    else if(host.text)host.text(x,y,ink,buf);
}
static void text(int x,int y,unsigned ink,const char* s){render(x,y,16384,ink,s,0);}
static void caption(int x,int y,int w,unsigned ink,const char* s){render(x,y,w,ink,s,0);}
static void label(int x,int y,int w,unsigned ink,const char* s){render(x,y,w,ink,s,1);}
static int no_target(unsigned plane){(void)plane;return 0;}
static int no_blit(unsigned p,int x,int y,int w,int h,int dx,int dy){
    (void)p;(void)x;(void)y;(void)w;(void)h;(void)dx;(void)dy;return 0;
}
static void no_shape(unsigned shape){(void)shape;}
int gdi_main(const GdiHost* h,UserGdi* out) {
    if(!out || out->abi!=OS_USER_GDI_ABI || out->bytes!=sizeof(*out))return 0;
    const GdiHostFx* ex=NULL;
    if(h && h->abi==OS_GDI_FX_HOST && h->bytes==sizeof(GdiHostFx)){
        ex=(const GdiHostFx*)h;
        if(!uifx_valid(ex->effects) || !ex->decor || (!h->fill)!=(!h->text))return 0;
    }else if(h && (h->abi!=OS_USER_GDI_ABI || h->bytes!=sizeof(*h) || !h->fill || !h->text))return 0;
    effects=ex?ex->effects:NULL;
    if(ex){const GdiDecor api={mask,rounded,icon,effects->ease};*ex->decor=api;}
    {GdiHost empty={0};host=h?*h:empty;}
    {GdiSurface empty={0};GdiRect rect={0};canvas=empty;bounds=dirty=rect;originX=originY=0;atlas=NULL;}
    {
        const UserGdi api={OS_USER_GDI_ABI,sizeof(UserGdi),
            {OS_GDI_ABI,sizeof(OsGdi),fill,text,encode_cyrillic,paint,line,caption,label,no_target,no_blit,no_shape,NULL},
            clip,surface,surface_at,damage,font_rows};
        *out=api;
    }
    return 1;
}
