#pragma once
#include <stdint.h>
#include "core/font_metrics.h"

// Device-independent display contract. The driver owns the mode list, ordered
// by preference. Only a successful begin publishes a drawable surface.
enum { PIXEL_XRGB8888=1, PIXEL_RGB332=2, DISPLAY_MODE_CAPACITY=20 };
typedef struct {
    unsigned width, height, format;
} VideoMode;
// A viewport into the common 80x25 character screen, measured in pixels.
typedef struct {
    int x,y,cellWidth,cellHeight,columns,rows,firstColumn,firstRow;
} ConsoleView;
enum { SURFACE_SCREEN, SURFACE_BACKGROUND, SURFACE_WINDOW, WINDOW_CAPACITY=32, SURFACE_LAST_WINDOW=SURFACE_WINDOW+WINDOW_CAPACITY-1 };
enum { CURSOR_ARROW, CURSOR_EW, CURSOR_NS, CURSOR_NWSE, CURSOR_NESW };
typedef struct {
    void (*screen)(int,int,int,unsigned,const char*);
    uint8_t (*glyph)(uint8_t,uint8_t);
    const VideoMode* modes;
    unsigned count;
    int (*begin)(unsigned index,VideoMode* actual);
    void (*end)(void); // idempotent return to the text console
    // Top-left origin, physical pixels, colors 0x00RRGGBB.
    void (*fill)(int x,int y,int w,int h,unsigned rgb);
    void (*text)(int x,int y,unsigned rgb,const char* ascii);
    void (*cursor)(int x,int y); // negative coordinates hide the sprite
    void (*console)(const ConsoleView* view,int reset); // null disables cells
    void (*present)(void); // commit changed cells before waiting for input
    // Optional off-screen planes. Blit targets the visible screen except for
    // screen-to-background capture when SURFACE_BACKGROUND is selected.
    int (*target)(unsigned plane);
    int (*blit)(unsigned plane,int sx,int sy,int w,int h,int dx,int dy);
    void (*cursorShape)(unsigned shape);
    void (*dropWindow)(unsigned plane);
    int (*upload)(int,int,unsigned,unsigned,const uint32_t*);
    int (*uploadStride)(int,int,unsigned,unsigned,const uint32_t*,unsigned);
    // Supervisor-only retained source. Pixels point to pinned, identity-mapped
    // Shared Memory, never a user VA. Null/clear before releasing backing.
    int (*bindClient)(unsigned plane,int x,int y,unsigned w,unsigned h,const uint32_t* pixels);
    void (*clearClient)(unsigned plane,int preserve);
    int (*presentClient)(int x,int y,unsigned w,unsigned h,const uint32_t* pixels,unsigned stride);
    void (*fontRows)(uint8_t*); // 256 packed 2-bit coverage glyphs, GUI_FONT_ATLAS_BYTES
    // Allocate exactly the window bounds; retain screen-coordinate drawing.
    int (*prepareWindow)(unsigned plane,int x,int y,unsigned w,unsigned h);
} Display;
