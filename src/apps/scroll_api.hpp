#pragma once
#include "core/gdi_api.h"
#include "core/devices.h"

namespace os::app {
// Vertical scrolling control shared by native and document GUI clients.
// Values are logical rows/items, not pixels. No heap or process state required.
struct ScrollBar {
    bool dragging=false;
    int grab=0;
    static unsigned limit(unsigned total,unsigned page){return total>page?total-page:0;}
    static unsigned bound(unsigned offset,unsigned total,unsigned page){const auto max=limit(total,page);return offset>max?max:offset;}
    static unsigned scale(unsigned a,unsigned b,unsigned d){
        if(!d)return 0;
        // Avoid overflow and compiler-specific 64-bit division helpers.
        uint64_t n=uint64_t(a)*b;unsigned result=0;
        uint64_t v=uint64_t(d)<<31;for(unsigned bit=0x80000000u;bit;bit>>=1,v>>=1){if(n>=v){n-=v;result|=bit;}}
        return result;
    }
    static GdiRect thumb(GdiRect r,unsigned total,unsigned page,unsigned offset){
        if(!limit(total,page)||r.h<=0)return r;
        int h=int(scale(unsigned(r.h),page,total));if(h<18)h=18;if(h>r.h)h=r.h;
        return {r.x,r.y+int(scale(unsigned(r.h-h),bound(offset,total,page),limit(total,page))),r.w,h};
    }
    void draw(const OsGdi& g,GdiRect track,unsigned total,unsigned page,unsigned offset)const{
        if(!limit(total,page))return;
        const auto t=thumb(track,total,page,offset);
        g.paint(track,0xd9e6ed);g.fill(t.x+2,t.y+1,t.w-4,t.h-2,0x5f92ab);
    }
    bool input(int key,const Pointer& p,GdiRect track,unsigned total,unsigned page,unsigned& offset,unsigned step=3){
        const auto max=limit(total,page);offset=bound(offset,total,page);
        if(!max){dragging=false;return false;}
        if(key==K_SCROLL_UP){offset=offset>step?offset-step:0;return true;}
        if(key==K_SCROLL_DOWN){offset+=step>max-offset?max-offset:step;return true;}
        if(key!=K_POINTER)return false;
        const auto t=thumb(track,total,page,offset);
        if(dragging){
            if(!(p.buttons&1)){dragging=false;return true;}
            const int y=p.y-track.y-grab,travel=track.h-t.h;
            offset=y<=0?0:y>=travel?max:scale(unsigned(y),max,unsigned(travel));return true;
        }
        if(!(p.pressed&1)||!track.contains(p.x,p.y))return false;
        if(t.contains(p.x,p.y)){dragging=true;grab=p.y-t.y;}
        else if(p.y<t.y)offset=offset>page?offset-page:0;
        else offset+=page>max-offset?max-offset:page;
        return true;
    }
};
}
