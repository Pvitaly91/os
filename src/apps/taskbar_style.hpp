#pragma once
#include "apps/desktop.hpp"
#include "apps/app_icons.hpp"
#include "apps/ui_theme.hpp"
#include "core/wall_clock.hpp"

namespace os::app::desktop {
// Both styles use the same hit boxes, including the clock-only redraw.
constexpr unsigned AuroraStrip=0x203047,AuroraRim=0x475870,AuroraInk=0xe5edf6;
constexpr unsigned AuroraActive=0x516076,AuroraActiveEdge=0x758398;
template<class Fill>
inline void auroraTray(const Layout& l,Fill fill,unsigned mask){
    if(l.compact)return;
    const auto r=l.clockRect();
    const int x=r.x-47,y=r.y+(r.h-12)/2;
    // These are decorative status glyphs. Leave them out on a busy bar
    // rather than letting the clock update draw over an open application.
    unsigned count=0;
    for(unsigned i=0;i<WINDOW_CAPACITY;++i)if(mask&(1u<<i))++count;
    if(l.desktopButton().w+int(count)*220>x-5)return;
    if(theme::decor && theme::decor->icon(x-2,y-2,UIFX_NETWORK,16,AuroraInk) &&
       theme::decor->icon(x+21,y-2,UIFX_VOLUME,16,AuroraInk))return;
    for(int i=0;i<3;++i){
        const int left=x+i*2,top=y+i*3,width=13-i*4;
        fill(left+2,top,width-4,1,AuroraInk);
        fill(left,top+1,2,1,AuroraInk);fill(left+width-2,top+1,2,1,AuroraInk);
    }
    fill(x+6,y+9,2,2,AuroraInk);
    fill(x+23,y+4,3,4,AuroraInk);
    for(int i=0;i<3;++i)fill(x+26+i,y+3-i,1,6+2*i,AuroraInk);
    fill(x+31,y+4,1,4,AuroraInk);fill(x+34,y+3,1,6,AuroraInk);
    fill(x+33,y+2,1,1,AuroraInk);fill(x+33,y+9,1,1,AuroraInk);
}
template<class Fill>
inline void auroraTask(Fill fill,Rect b,bool focus){
    const unsigned edge=focus?AuroraActiveEdge:0x536174,face=focus?AuroraActive:0x364559;
    const int x=b.x+1,y=b.y+2,w=b.w-2,h=b.h-4;
    if(w<10||h<10){fill(x,y,w,h,face);return;}
    // Rounded outline followed by a nearly flat, softly highlighted face.
    fill(x+3,y,w-6,h,edge);fill(x+1,y+1,w-2,h-2,edge);fill(x,y+3,w,h-6,edge);
    fill(x+3,y+1,w-6,h-2,face);fill(x+2,y+2,w-4,h-4,face);fill(x+1,y+3,w-2,h-6,face);
}
template<class Fill,class Label>
inline void panelClock(const Layout& l,uint32_t time,Fill fill,Label label) {
    const auto r=l.clockRect();
    if(theme::aurora()){
        fill(r.x,r.y,r.w,r.h,AuroraStrip);
        char stamp[17];os::clock::format(time,stamp);
        label(r.x+6,r.y+(r.h-GUI_FONT_H)/2,r.w-6,AuroraInk,stamp);
        return;
    }
    theme::gradientV(fill,r.x,r.y,r.w,r.h,theme::TaskbarTop,theme::TaskbarBot);
    theme::vline(fill,r.x,r.y+4,r.h-8,theme::TaskbarHighlight);
    // Compact system tray indicators (network bars + speaker) before clock.
    if(!l.compact && r.w>=150){
        const int ty=r.y+(r.h-10)/2;
        const int nx=r.x-42;
        if(nx>l.desktopButton().w+4){
            if(!theme::decor || !theme::decor->icon(nx-3,ty-3,UIFX_NETWORK,16,theme::TrayIcon) ||
               !theme::decor->icon(nx+15,ty-3,UIFX_VOLUME,16,theme::TrayIcon)){
            // Tiny network signal bars (Basic fallback).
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
    }
    char stamp[17];os::clock::format(time,stamp);
    label(r.x+6,r.y+(r.h-GUI_FONT_H)/2,r.w-6,theme::TrayText,stamp);
}
template<class Fill,class Label>
inline void panelBase(const Layout& l,unsigned accent,Fill fill,Label label,uint32_t time=0,unsigned mask=~0u) {
    const int bh=l.height-l.barY;
    const auto b=l.desktopButton();
    const bool light=theme::aurora();
    if(light){
        fill(0,l.barY,l.width,bh,AuroraStrip);
        fill(0,l.barY,l.width,1,AuroraRim);
        auroraTray(l,fill,mask);
    }else{
        theme::gradientV(fill,0,l.barY,l.width,bh,theme::TaskbarTop,theme::TaskbarBot);
        theme::hline(fill,0,l.barY,l.width,theme::TaskbarHighlight);
        theme::gradientV(fill,b.x+2,b.y+2,b.w-4,b.h-4,theme::StartBtnHi,theme::StartBtnBg);
        theme::outline(fill,b.x+2,b.y+2,b.w-4,b.h-4,theme::StartBtnBorder);
        theme::hline(fill,b.x+3,b.y+3,b.w-6,0x73a6bf);
    }
    const int size=l.compact?5:7,gap=2;
    const int x=b.x+(b.w-2*size-gap)/2,y=b.y+(b.h-2*size-gap)/2;
    for(int row=0;row<2;++row)for(int col=0;col<2;++col)
        fill(x+col*(size+gap),y+row*(size+gap),size,size,light?AuroraInk:(row==0 && col==0)?0xe9fbff:color(accent));
    panelClock(l,time,fill,label);
}
template<class Fill,class Label>
inline void panelTask(const Layout& l,unsigned accent,unsigned slot,const char* title,bool focus,Fill fill,Label label,unsigned mask=1) {
    const auto b=l.taskButtonFor(mask,slot);
    if(b.w<6 || b.h<6)return;
    if(theme::aurora())auroraTask(fill,b,focus);
    else if(focus){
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
    if(theme::aurora())auroraTask(fill,b,focus);
    else if(focus){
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
