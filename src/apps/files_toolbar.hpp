#pragma once
#include "apps/ui_theme.hpp"
#include "core/gdi_api.h"
#include <string.h>

namespace os::app::files_toolbar {
// Original 16 x 14 outline glyphs. The high bit of each row is the left edge.
// Keep the bitmaps independent of the current font and draw runs with GDI so
// the low-memory direct path and retained surfaces use identical glyphs.
constexpr uint16_t glyphs[][14]={
    // Up
    {0x0100,0x0380,0x0540,0x0920,0x1110,0x2108,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100,0x0100},
    // Open
    {0x7c00,0x8200,0x81f8,0x8004,0x8004,0x8ffe,0x9001,0x9001,0x9002,0xa002,0xa004,0xc004,0xc008,0x7ff0},
    // View
    {0x0000,0xc7ff,0xc000,0x0000,0x0000,0x0000,0xc7ff,0xc000,0x0000,0x0000,0x0000,0xc7ff,0xc000,0x0000},
    // Edit
    {0x001c,0x0022,0x0041,0x00a1,0x0112,0x020c,0x0408,0x0810,0x1020,0x2040,0x3080,0x4900,0x4600,0xf800},
    // Copy
    {0x07fc,0x0802,0x0802,0x0802,0x7c02,0x8802,0x8802,0x8802,0x8802,0x87fc,0x8020,0x8020,0x8020,0x7fc0},
    // Paste
    {0x03c0,0x0420,0x3c3c,0x47e2,0x4002,0x4002,0x4002,0x4002,0x4002,0x4002,0x4002,0x4002,0x4002,0x3ffc},
    // New folder
    {0x7c00,0x8200,0x81fc,0x8002,0x8002,0x8002,0x8000,0x8008,0x8008,0x8008,0x807f,0x8008,0x8008,0x7f88},
    // Search
    {0x0f80,0x3060,0x4010,0x4010,0x8008,0x8008,0x8008,0x4010,0x4010,0x3060,0x0f90,0x0008,0x0004,0x0002},
};

inline void command(const OsGdi& g,GdiRect cell,unsigned icon,const char* label,bool enabled){
    const unsigned ink=enabled?theme::TextPrimary:theme::TextMuted;
    const int width=int(strlen(label))*GUI_FONT_W;
    const int x=cell.x+(cell.w-width-20)/2,y=cell.y+(cell.h-14)/2;
    if(icon>=8)return;
    if(!theme::decor || !theme::decor->icon(x,y-1,UIFX_UP+icon,16,ink))for(int row=0;row<14;++row){
        const unsigned bits=glyphs[icon][row];
        for(int i=0;i<16;){
            if(!(bits&(0x8000u>>i))){++i;continue;}
            const int start=i++;
            while(i<16 && (bits&(0x8000u>>i)))++i;
            g.fill(x+start,y+row,i-start,1,ink);
        }
    }
    g.caption(x+20,cell.y+(cell.h-GUI_FONT_H)/2,width,ink,label);
}

// A one-pixel lower edge gives light panels separation from the window.
inline void panel(const OsGdi& g,GdiRect box,unsigned color){
    theme::rounded(g.fill,box.x,box.y+1,box.w,box.h,6,theme::HeaderLine);
    theme::rounded(g.fill,box.x,box.y,box.w,box.h,6,color);
}
}
