#include "core/devices.h"
#include "machine.h"
#include "graphics/raster.h"
#include "graphics/console.h"
#include "graphics/gui_font.h"
#include "io.h"

static unsigned active;
static unsigned firmwareMode;
static Framebuffer firmwareSurface;
static void firmware_present(void);
static void screen(int x,int y,int width,unsigned color,const char* text) {
    if (active || firmwareMode) { console_write(x,y,width,color,text);if(firmwareMode&&!active)firmware_present();return; }
    volatile uint16_t* vga=(volatile uint16_t*)0xb8000;
    if (y<0 || y>=25 || x<0 || x>=80) return;
    for (int i=0;i<width && i+x<80;++i) {
        unsigned char c=*text ? (unsigned char)*text++ : ' ';
        vga[80*y+x+i]=(uint16_t)((color<<8)|c);
    }
}

// Preserve the BIOS mode and the installed 8x16 font across the optional
// graphics modes. Hardware access stays inside this x86 driver.
typedef struct {
    uint8_t misc,seq[5],crtc[25],gc[9],attr[21];
} Mode;
static Mode original;
static const Mode pixels={
    0x63,{3,1,15,0,14},
    {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0,0x41,0,0,0,0,0,0,
     0x9c,0x0e,0x8f,0x28,0x40,0x96,0xb9,0xa3,0xff},
    {0,0,0,0,0,0x40,5,15,0xff},
    {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,0x41,0,15,0,0}
};
static uint8_t palette[256*3],font[256][16];
static void font_rows(uint8_t* out){raster_window_font(out,&font[0][0]);}
static volatile uint8_t* const aperture=(volatile uint8_t*)0xa0000;
static uint8_t reg(uint16_t port,unsigned index) {
    out8(port,(uint8_t)index);
    return in8(port+1);
}
static void set(uint16_t port,unsigned index,uint8_t value) {
    out8(port,(uint8_t)index);
    out8(port+1,value);
}
static void capture(void) {
    original.misc=in8(0x3cc);
    for (unsigned i=0;i<5;++i) original.seq[i]=reg(0x3c4,i);
    for (unsigned i=0;i<25;++i) original.crtc[i]=reg(0x3d4,i);
    for (unsigned i=0;i<9;++i) original.gc[i]=reg(0x3ce,i);
    for (unsigned i=0;i<21;++i) {
        in8(0x3da); out8(0x3c0,(uint8_t)i);
        original.attr[i]=in8(0x3c1);
    }
    in8(0x3da); out8(0x3c0,0x20);
    out8(0x3c7,0);
    for (unsigned i=0;i<sizeof(palette);++i) palette[i]=in8(0x3c9);
}
static void apply(const Mode* m) {
    set(0x3c4,0,1);
    out8(0x3c2,m->misc);
    for (unsigned i=1;i<5;++i) set(0x3c4,i,m->seq[i]);
    set(0x3c4,0,3);
    set(0x3d4,0x11,(uint8_t)(reg(0x3d4,0x11)&0x7f));
    for (unsigned i=0;i<25;++i) set(0x3d4,i,m->crtc[i]);
    for (unsigned i=0;i<9;++i) set(0x3ce,i,m->gc[i]);
    for (unsigned i=0;i<21;++i) {
        in8(0x3da); out8(0x3c0,(uint8_t)i); out8(0x3c0,m->attr[i]);
    }
    in8(0x3da); out8(0x3c0,0x20);
}
static void font_plane(int restore) {
    set(0x3c4,2,4); set(0x3c4,4,6);
    set(0x3ce,4,2); set(0x3ce,5,0); set(0x3ce,6,4);
    for (unsigned i=0;i<256;++i) for (unsigned j=0;j<16;++j) {
        if (restore) aperture[32*i+j]=font[i][j];
        else font[i][j]=aperture[32*i+j];
    }
}

// QEMU standard VGA PCI (1234:1111), primary VGA on bus 0. BAR0 is
// assigned by the firmware. Never assume the ISA framebuffer address.
enum { VbeId=0, Xres=1, Yres=2, Bpp=3, Enable=4, VirtualWidth=6,
       VirtualHeight=7, XOffset=8, YOffset=9, Memory64K=10, Linear=0x41 };
static uint32_t base,capacity;
static VideoMode modes[DISPLAY_MODE_CAPACITY];
static unsigned count;
static void firmware_present(void){console_present(&font[0][0]);}
static int firmware_text(void){
    if(!raster_bind(&firmwareSurface))return 0;
    ConsoleView view={(int)(firmwareSurface.mode.width-640)/2,(int)(firmwareSurface.mode.height-400)/2,8,16,80,25,0,0};
    raster_fill(0,0,firmwareSurface.mode.width,firmwareSurface.mode.height,0x0c1828);
    console_view(&view,1);firmware_present();return 1;
}
static int firmware_init(const Devices* d,const BootFramebuffer* p){
    if(!p||p->width<640||p->height<400||p->width>4096||p->height>2160||p->pitch<p->width*4||
       p->height>p->bytes/p->pitch||!d->mapMmio||!d->mapMmio(p->base,p->bytes))return 0;
    firmwareSurface.mode.width=p->width;firmwareSurface.mode.height=p->height;firmwareSurface.mode.format=PIXEL_XRGB8888;
    firmwareSurface.pixels=(volatile uint8_t*)p->base;firmwareSurface.pitch=p->pitch;firmwareSurface.capacity=p->bytes;
    for(unsigned c=0;c<256;c++)for(unsigned y=0;y<16;y++){
        unsigned row=0;
        for(unsigned x=0;x<8;x++)if(gui_coverage(&gui_font[0][0],c,x*GUI_FONT_W/8,y*GUI_FONT_H/16)>=2)row|=128u>>x;
        font[c][y]=(uint8_t)row;
    }
    firmwareMode=1;count=1;modes[0]=firmwareSurface.mode;
    return firmware_text();
}

static uint32_t pci_read(uint32_t address) {
    uint32_t result;
    __asm {
        mov dx, 0cf8h
        mov eax, address
        out dx, eax
        mov dx, 0cfch
        in eax, dx
        mov result, eax
    }
    return result;
}
static uint16_t vbe_read(uint16_t index) {
    out16(0x1ce,index);
    return in16(0x1cf);
}
static void vbe_write(uint16_t index,unsigned value) {
    out16(0x1ce,index);
    out16(0x1cf,(uint16_t)value);
}
static int linear_available(const Devices* d) {
    for (unsigned slot=0;slot<32;++slot) {
        const uint32_t address=0x80000000u|(slot<<11);
        if (pci_read(address)!=0x11111234u || (pci_read(address+8)>>16)!=0x0300 ||
            !(pci_read(address+4)&2)) continue;
        uint32_t bar=pci_read(address+16);
        if ((bar&7) || bar<0x04000000u) continue;
        uint16_t id=vbe_read(VbeId);
        if (id<0xb0c0 || id>0xb0c5 || (vbe_read(Enable)&1)) continue;
        unsigned units=vbe_read(Memory64K);
        if (!units || units==0xffff) continue;
        base=bar&~15u;
        capacity=units<<16;
        if (capacity-1>UINT32_MAX-base) continue;
        // The aperture must be mapped by the kernel before the driver uses it. A20 must
        // remain enabled across the first MiB of the linear aperture.
        uint8_t gate=in8(0x92);
        if (!(gate&2)) out8(0x92,(uint8_t)((gate|2)&~1u));
        return (in8(0x92)&2)!=0 && d->mapMmio && d->mapMmio(base,capacity);
    }
    return 0;
}
static void add_mode(unsigned w,unsigned h,unsigned format) {
    if (count>=DISPLAY_MODE_CAPACITY || (format==PIXEL_XRGB8888 && w*h*4>capacity)) return;
    modes[count].width=w;
    modes[count].height=h;
    modes[count++].format=format;
}
static int linear_mode(VideoMode m,Framebuffer* f) {
    vbe_write(Enable,0);
    vbe_write(Xres,m.width);
    vbe_write(Yres,m.height);
    vbe_write(Bpp,32);
    vbe_write(Enable,Linear);
    // The device may clamp an unsupported request. Validate the actual
    // geometry and scan line length before the first framebuffer write.
    unsigned stride=vbe_read(VirtualWidth);
    if (!(vbe_read(Enable)&1) || vbe_read(Bpp)!=32 || vbe_read(Xres)!=m.width ||
        vbe_read(Yres)!=m.height || stride<m.width || vbe_read(VirtualHeight)<m.height ||
        vbe_read(XOffset) || vbe_read(YOffset)) return 0;
    f->pixels=(volatile uint8_t*)base;
    f->pitch=stride*4;
    f->capacity=capacity;
    return raster_bind(f);
}
static int legacy_mode(Framebuffer* f) {
    apply(&pixels);
    // RGB332 indices, expanded to the six-bit VGA DAC.
    out8(0x3c8,0);
    for (unsigned i=0;i<256;++i) {
        out8(0x3c9,(uint8_t)((i>>5)*9));
        out8(0x3c9,(uint8_t)(((i>>2)&7)*9));
        out8(0x3c9,(uint8_t)((i&3)*21));
    }
    f->pixels=aperture;
    f->pitch=320;
    f->capacity=65536;
    return raster_bind(f);
}
static void end_graphics(void) {
    if (!active) return;
    console_view(0,0);
    raster_release();
    if(firmwareMode){active=0;firmware_text();return;}
    if (active==PIXEL_XRGB8888) vbe_write(Enable,0);
    // Restore text addressing (including CRTC byte/word addressing) before
    // writing plane 2. The linear mode can leave a different memory layout.
    apply(&original);
    font_plane(1);
    set(0x3c4,2,original.seq[2]); set(0x3c4,4,original.seq[4]);
    for (unsigned i=4;i<=6;++i) set(0x3ce,i,original.gc[i]);
    out8(0x3c8,0);
    for (unsigned i=0;i<sizeof(palette);++i) out8(0x3c9,palette[i]);
    active=0;
}
static int begin_graphics(unsigned index,VideoMode* actual) {
    if (active || index>=count || !actual) return 0;
    if(firmwareMode){console_view(0,0);if(!raster_bind(&firmwareSurface)){firmware_text();return 0;}active=PIXEL_XRGB8888;*actual=firmwareSurface.mode;return 1;}
    Framebuffer f={0};
    f.mode=modes[index];
    capture();
    font_plane(0);
    active=f.mode.format;
    int ok=active==PIXEL_XRGB8888 ? linear_mode(f.mode,&f) : legacy_mode(&f);
    if (!ok) { end_graphics(); return 0; }
    *actual=f.mode;
    return 1;
}
static void present_console(void) { if (active||firmwareMode) console_present(&font[0][0]); }
static const OsMemory* videoMemory;
static int target(unsigned plane) {
    return raster_target(plane);
}
static int prepare_window(unsigned plane,int x,int y,unsigned w,unsigned h) {
    return raster_prepare_window(plane,x,y,w,h,videoMemory);
}
int driver_main(Devices* d) {
    if (!accepts_devices(d)) return DRIVER_ERROR;
    const BootFramebuffer* fb=devices_firmware_display(d);
    if(fb){if(!firmware_init(d,fb))return DRIVER_ERROR;}
    else {
    font_init();
    set(0x3d4,0x0a,0x20);
    count=0;
    if (linear_available(d)) {
        add_mode(800,600,PIXEL_XRGB8888);
        add_mode(1024,768,PIXEL_XRGB8888);
        add_mode(640,480,PIXEL_XRGB8888);
    }
    add_mode(320,200,PIXEL_RGB332);
    if(count>1) {
        // Keep historical indices 0..3, including the low-memory VGA mode.
        static const uint16_t wide[][2]={{1152,864},{1280,960},{1600,1200},{1280,1024},
            {960,540},{1280,720},{1600,900},{1920,1080},
            {1280,800},{1440,900},{1680,1050},{1680,720},{1280,768}};
        vbe_write(Enable,2); // GETCAPS, with linear mode disabled
        const unsigned maxX=vbe_read(Xres),maxY=vbe_read(Yres),maxBpp=vbe_read(Bpp);
        vbe_write(Enable,0);
        if(maxBpp>=32)for(unsigned i=0;i<sizeof wide/sizeof wide[0];++i)
            if(wide[i][0]<=maxX && wide[i][1]<=maxY)add_mode(wide[i][0],wide[i][1],PIXEL_XRGB8888);
    }
    }
    d->display.screen=screen;
    d->display.glyph=cyrillic;
    d->display.modes=modes;
    d->display.count=count;
    d->display.begin=begin_graphics;
    d->display.end=end_graphics;
    d->display.fill=raster_fill;
    d->display.text=raster_text;
    d->display.cursor=raster_cursor;
    d->display.cursorShape=raster_cursor_shape;
    d->display.console=console_view;
    d->display.present=present_console;
    videoMemory=d->videoMemory;
    d->display.target=target;
    d->display.blit=raster_blit;
    d->display.upload=raster_upload;
    d->display.uploadStride=raster_upload_stride;
    d->display.fontRows=font_rows;
    d->display.bindClient=raster_bind_client;
    d->display.presentClient=raster_present_client;
    d->display.clearClient=raster_clear_client;
    d->display.dropWindow=raster_drop_window;
    d->display.prepareWindow=prepare_window;
    return DRIVER_READY;
}
