#pragma once
#include "core/display.h"
#include "core/memory_api.h"

#ifdef __cplusplus
extern "C" {
#endif
// One surface per display module. pitch and capacity are in bytes.
// XRGB8888 means native 32-bit words. RGB332 needs a matching DAC palette.
typedef struct {
    VideoMode mode;
    volatile uint8_t* pixels;
    unsigned pitch, capacity;
} Framebuffer;
int raster_bind(const Framebuffer* surface);
int raster_cache(const OsMemory* memory);
int raster_cache_window(unsigned plane,const OsMemory* memory);
int raster_prepare_window(unsigned plane,int x,int y,unsigned w,unsigned h,const OsMemory* memory);
void raster_drop_window(unsigned plane);
void raster_release(void);
int raster_upload(int x,int y,unsigned w,unsigned h,const uint32_t* pixels);
int raster_upload_stride(int x,int y,unsigned w,unsigned h,const uint32_t* pixels,unsigned stride);
void raster_window_font(uint8_t* out,const uint8_t* glyphs);
int raster_present_client(int x,int y,unsigned w,unsigned h,const uint32_t* pixels,unsigned stride);
int raster_bind_client(unsigned plane,int x,int y,unsigned w,unsigned h,const uint32_t* pixels);
void raster_clear_client(unsigned plane,int preserve);
int raster_target(unsigned plane);
int raster_blit(unsigned plane,int sx,int sy,int w,int h,int dx,int dy);
void raster_fill(int x,int y,int w,int h,unsigned rgb);
void raster_text(int x,int y,unsigned rgb,const char* s);
void raster_glyph(int x,int y,int w,int h,unsigned rgb,const uint8_t* glyph);
void raster_cursor(int x,int y);
void raster_cursor_shape(unsigned shape);
#ifdef __cplusplus
}
#endif
