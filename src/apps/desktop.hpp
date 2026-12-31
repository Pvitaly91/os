#pragma once
#include "core/program.hpp"

namespace os::app::desktop {
struct Rect {
    int x,y,w,h;
    bool contains(int px,int py) const {
        return px>=x && py>=y && px<x+w && py<y+h;
    }
};
// Coordinates in native pixels. Painting and pointing share the same bounds.
struct Layout {
    int width,height;
    bool compact;
    int barY;
    explicit Layout(VideoMode mode) : width(int(mode.width)), height(int(mode.height)),
        compact(width<600 || height<400), barY(height-(compact ? 22 : 32)) {}
    Rect icon(int i) const {
        return compact ? Rect{6,6+55*i,78,50} : Rect{16,16+78*i,84,70};
    }
    Rect desktopButton() const {return {0,barY+1,compact?34:50,height-barY-1};}
    Rect clockRect() const {return {width-164,barY+1,164,height-barY-1};}
    Rect taskButton(unsigned i,unsigned count=1) const {
        const int start=desktopButton().w, available=clockRect().x-start;
        if(!count || i>=count)return {start,barY+1,0,0};
        const int span=available<int(count)*220?available:int(count)*220;
        const int left=start+int(i)*span/int(count), right=start+int(i+1)*span/int(count);
        return {left,barY+1,right-left-2,height-barY-1};
    }
    Rect taskButtonFor(unsigned mask,unsigned slot) const {
        unsigned count=0,rank=0;
        for(unsigned i=0;i<WINDOW_CAPACITY;++i)if(mask&(1u<<i)){++count;if(i<slot)++rank;}
        return taskButton(rank,count);
    }
};
inline const char* programName(Action a) {
    return a==Action::Files ? "Files" : a==Action::Edit ? "Editor" :
        a==Action::Settings ? "Settings" : a==Action::Shutdown ? "Shutdown" : "Desktop";
}
struct WindowLayout {
    Layout desktop;
    Rect frame,close,home;
    ConsoleView view;
    explicit WindowLayout(VideoMode m):desktop(m) {
        const int w=desktop.width,h=desktop.barY;
        const bool small=desktop.compact;
        const int cw=small ? 8 : w>=672 ? 8 : 7;
        const int ch=small ? 8 : h>=444 ? 16 : 14;
        int cols=(w-12)/cw,rows=(h-32)/ch;
        if (cols>80) cols=80;
        if (rows>25) rows=25;
        view={ (w-cols*cw)/2, (h-22-rows*ch)/2+22, cw,ch,cols,rows,0,0 };
        frame={view.x-3,view.y-22,cols*cw+6,rows*ch+25};
        close={frame.x+frame.w-23,frame.y+2,21,18};
        home=desktop.desktopButton();
    }
};
inline int pageOffset(int start,int step,int total) {
    if (total<=step || start>=total-step) return 0;
    return start+step<total-step ? start+step : total-step;
}
inline const char* label(int i) { return module::metadata(i==0?module::Id::Manager:i==1?module::Id::Editor:module::Id::Settings).name; }
inline int labelWidth(int i) { return (i==0 ? 5 : i==1 ? 6 : 8)*GUI_FONT_W-1; }
inline unsigned color(unsigned accent) {
    return accent==1 ? 0x72baff : accent==2 ? 0xffc56c : 0x53ead3;
}
inline char* number(char* dest,unsigned n) {
    char digits[10];
    unsigned i=0;
    do { digits[i++]=char('0'+n%10); n/=10; } while (n);
    while (i) *dest++=digits[--i];
    return dest;
}
inline void describe(VideoMode mode,char (&out)[32]) {
    char* p=number(out,mode.width);
    *p++='x';
    p=number(p,mode.height);
    *p++='x';
    p=number(p,mode.format==PIXEL_XRGB8888 ? 32 : 8);
    *p=0;
}
// Try the user's choice, then each remaining mode once in driver preference order.
inline bool open(const Display& d,unsigned& choice,VideoMode& actual) {
    if (!d.begin || !d.end || !d.count || !d.modes) return false;
    if (choice>=d.count) choice=0;
    for (unsigned i=0;i<d.count;++i) {
        unsigned index=!i ? choice : i<=choice ? i-1 : i;
        if (!d.begin(index,&actual)) continue;
        if (actual.width>=320 && actual.height>=200 && actual.width<=16384 && actual.height<=16384 &&
            (actual.format==PIXEL_XRGB8888 || actual.format==PIXEL_RGB332)) {
            choice=index;
            return true;
        }
        d.end();
    }
    return false;
}
}
