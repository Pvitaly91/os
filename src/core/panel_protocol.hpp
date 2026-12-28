#pragma once
#include "core/user_calls.hpp"
#include "apps/desktop.hpp"
#include "core/wall_clock.hpp"

namespace os::panel {
// Kernel validates an entire pointer-free response before touching the display.
// Text and rectangles must fit either the bottom strip or the projected frame.
inline bool valid(const user::PanelRequest& q,const user::PanelResponse& r) {
    using namespace user;
    using namespace app;
    if(!q.token || r.token!=q.token || r.count>PanelCommands ||
       q.width<320 || q.height<200 || q.width>16384 || q.height>16384 ||
       (q.clock && !os::clock::valid(q.clock)) || q.accent>2 || (q.program>uint32_t(Action::Launch) && q.program!=PanelManaged))return false;
    const bool shell=q.program==uint32_t(Action::Shell);
    if(q.program==PanelManaged) {
        if(q.x!=-1 || q.y!=-1 || q.focus>PanelSlots || r.count)return false;
        return r.surfaceToken ? r.result==-1 : r.result==PanelFallback;
    }
    if(q.x>=0)return !r.surfaceToken && r.count==0 && r.result>=-1 && r.result<=(shell?-1:0);
    if(r.result!=-1 || (!r.count && (!shell || !r.surfaceToken)))return false;
    const desktop::Layout l({q.width,q.height,q.format});
    const desktop::WindowLayout win({q.width,q.height,q.format});
    for(unsigned i=0;i<r.count;++i) {
        const auto& c=r.commands[i];
        if(c.rgb>0xffffff || c.x<0 || c.y<0 || c.x>=l.width || c.y>=l.height)return false;
        int w=c.w,h=c.h;
        if(c.kind==PanelText) {
            unsigned n=0;while(n<PanelTextBytes && c.text[n])++n;
            if(!n || n==PanelTextBytes)return false;
            w=int(n)*GUI_FONT_W;h=GUI_FONT_H;
        } else if(c.kind!=PanelFill)return false;
        if(w<=0 || h<=0 || w>l.width-c.x || h>l.height-c.y)return false;
        if(c.y>=l.barY){if(r.surfaceToken)return false;continue;}
        const auto& f=win.frame;
        if(shell || c.x<f.x || c.y<f.y || c.x+w>f.x+f.w+4 || c.y+h>f.y+f.h+4)return false;
    }
    return true;
}
}
