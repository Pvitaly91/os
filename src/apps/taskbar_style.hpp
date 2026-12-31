#pragma once
#include "apps/desktop.hpp"
#include "apps/app_icons.hpp"
#include "apps/ui_theme.hpp"
#include "core/wall_clock.hpp"

namespace os::app::desktop {
// One taskbar theme and geometry for all graphical modes. Desktop is a
// system control; task buttons are reserved for actually open windows.
template<class Fill,class Label>
inline void panelClock(const Layout& l,uint32_t time,Fill fill,Label label) {
    const auto r=l.clockRect();
    theme::gradientV(fill,r.x,r.y,r.w,r.h,theme::TaskbarTop,theme::TaskbarBot);
    theme::vline(fill,r.x,r.y+4,r.h-8,theme::TaskbarHighlight);
    // Compact system tray indicators (network bars + speaker) before clock.
    if(!l.compact && r.w>=150){
        const int ty=r.y+(r.h-10)/2;
        const int nx=r.x-42;
        if(nx>l.desktopButton().w+4){
            // Tiny network signal bars
            fill(nx,ty+7,2,3,theme::TrayIcon);
            fill(nx+3,ty+5,2,5,theme::TrayIcon);
            fill(nx+6,ty+2,2,8,theme::TrayIcon);
            // Tiny speaker glyph
            const int sx=nx+16;
            fill(sx,ty+3,3,4,theme::TrayIcon);
            fill(sx+3,ty+1,2,8,theme::TrayIcon);
            fill(sx+6,ty+3,1,4,0x8ac9de);
            fill(sx+8,ty+1,1,8,0x8ac9de);
        }
    }
    char stamp[17];os::clock::format(time,stamp);
    label(r.x+6,r.y+(r.h-GUI_FONT_H)/2,r.w-6,theme::TrayText,stamp);
}
template<class Fill,class Label>
inline void panelBase(const Layout& l,unsigned accent,Fill fill,Label label,uint32_t time=0) {
    const int bh=l.height-l.barY;
    theme::gradientV(fill,0,l.barY,l.width,bh,theme::TaskbarTop,theme::TaskbarBot);
    theme::hline(fill,0,l.barY,l.width,theme::TaskbarHighlight);
    const auto b=l.desktopButton();
    theme::gradientV(fill,b.x+2,b.y+2,b.w-4,b.h-4,theme::StartBtnHi,theme::StartBtnBg);
    theme::outline(fill,b.x+2,b.y+2,b.w-4,b.h-4,theme::StartBtnBorder);
    theme::hline(fill,b.x+3,b.y+3,b.w-6,0x73a6bf);
    const int size=l.compact?5:7,gap=2;
    const int x=b.x+(b.w-2*size-gap)/2,y=b.y+(b.h-2*size-gap)/2;
    for(int row=0;row<2;++row)for(int col=0;col<2;++col)
        fill(x+col*(size+gap),y+row*(size+gap),size,size,(row==0 && col==0)?0xe9fbff:color(accent));
    panelClock(l,time,fill,label);
}
template<class Fill,class Label>
inline void panelTask(const Layout& l,unsigned accent,unsigned slot,const char* title,bool focus,Fill fill,Label label,unsigned mask=1) {
    const auto b=l.taskButtonFor(mask,slot);
    if(b.w<6 || b.h<6)return;
    if(focus){
        theme::gradientV(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskActiveHi,theme::TaskActiveBg);
        theme::outline(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskActiveEdge);
        theme::hline(fill,b.x+3,b.y+b.h-3,b.w-6,color(accent));
    }else{
        theme::gradientV(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskInactiveHi,theme::TaskInactiveBg);
        theme::outline(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskInactiveEdge);
    }
    label(b.x+7,b.y+(b.h-GUI_FONT_H)/2,b.w-14,focus?0xffffff:theme::TrayText,title);
}
template<class Label>
inline void panelTaskIcon(const Layout& l,unsigned accent,unsigned slot,const char* title,bool focus,
                          void (*fill)(int,int,int,int,unsigned),Label label,unsigned mask,module::Id program) {
    const auto b=l.taskButtonFor(mask,slot);
    if(b.w<6 || b.h<6)return;
    if(focus){
        theme::gradientV(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskActiveHi,theme::TaskActiveBg);
        theme::outline(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskActiveEdge);
        if(b.w>10)theme::hline(fill,b.x+3,b.y+b.h-3,b.w-6,color(accent));
    }else{
        theme::gradientV(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskInactiveHi,theme::TaskInactiveBg);
        theme::outline(fill,b.x+1,b.y+2,b.w-2,b.h-4,theme::TaskInactiveEdge);
    }
    const int maxSize=l.compact?14:20;
    const int size=b.w-6<maxSize?b.w-6:maxSize;
    if(size<10)return;
    const bool caption=b.w>=size+14+3*GUI_FONT_W;
    const int x=caption?b.x+6:b.x+(b.w-size)/2;
    icons::application(fill,x,b.y+(b.h-size)/2,program,size);
    if(caption)label(x+size+6,b.y+(b.h-GUI_FONT_H)/2,b.x+b.w-x-size-10,focus?0xffffff:theme::TrayText,title);
}
}
