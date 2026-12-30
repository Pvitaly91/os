#pragma once
#include "apps/desktop.hpp"
#include "apps/app_icons.hpp"
#include "core/wall_clock.hpp"

namespace os::app::desktop {
// One taskbar theme and geometry for all graphical modes. Desktop is a
// system control; task buttons are reserved for actually open windows.
template<class Fill,class Label>
inline void panelClock(const Layout& l,uint32_t time,Fill fill,Label label) {
    const auto r=l.clockRect();
    fill(r.x,r.y,r.w,r.h,0x0c1929);
    char stamp[17];os::clock::format(time,stamp);
    label(r.x+r.w-148,r.y+(r.h-GUI_FONT_H)/2,144,0xc7d9ef,stamp);
}
template<class Fill,class Label>
inline void panelBase(const Layout& l,unsigned accent,Fill fill,Label label,uint32_t time=0) {
    fill(0,l.barY,l.width,l.height-l.barY,0x0c1929);
    fill(0,l.barY,l.width,1,0x30455f);
    const auto b=l.desktopButton();
    fill(b.x,b.y,b.w,b.h,0x102237);
    const int size=l.compact?6:7,gap=2;
    const int x=b.x+(b.w-2*size-gap)/2,y=b.y+(b.h-2*size-gap)/2;
    for(int row=0;row<2;++row)for(int col=0;col<2;++col)
        fill(x+col*(size+gap),y+row*(size+gap),size,size,(row==0 && col==0)?0xe0fff9:color(accent));
    panelClock(l,time,fill,label);
}
template<class Fill,class Label>
inline void panelTask(const Layout& l,unsigned accent,unsigned slot,const char* title,bool focus,Fill fill,Label label,unsigned mask=1) {
    const auto b=l.taskButtonFor(mask,slot);
    fill(b.x,b.y,b.w,b.h,focus?0x1e334b:0x263c54);
    if(focus && b.w>6)fill(b.x+3,b.y+b.h-2,b.w-6,2,color(accent));
    label(b.x+5,b.y+(b.h-GUI_FONT_H)/2,b.w-10,focus?0xffffff:0xc7d9ef,title);
}
template<class Label>
inline void panelTaskIcon(const Layout& l,unsigned accent,unsigned slot,const char* title,bool focus,
                          void (*fill)(int,int,int,int,unsigned),Label label,unsigned mask,module::Id program) {
    const auto b=l.taskButtonFor(mask,slot);
    fill(b.x,b.y,b.w,b.h,focus?0x1e334b:0x263c54);
    if(focus && b.w>6)fill(b.x+3,b.y+b.h-2,b.w-6,2,color(accent));
    const int maxSize=l.compact?16:22;
    const int size=b.w-4<maxSize?b.w-4:maxSize;
    if(size<10)return;
    const bool caption=b.w>=size+12+3*GUI_FONT_W;
    const int x=caption?b.x+5:b.x+(b.w-size)/2;
    icons::application(fill,x,b.y+(b.h-size)/2,program,size);
    if(caption)label(x+size+5,b.y+(b.h-GUI_FONT_H)/2,b.x+b.w-x-size-9,focus?0xffffff:0xc7d9ef,title);
}
}
