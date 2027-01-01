#pragma once
#include "core/user_calls.hpp"
#include "core/gui_api.h"
#include "apps/desktop.hpp"

namespace os::wm {
using namespace user;
using Rect=DisplayRect;
enum { Left=1, Right=2, Top=4, Bottom=8, Move=16 };
inline int lo(int a,int b){return a<b?a:b;}
inline int hi(int a,int b){return a>b?a:b;}
inline int clamp(int v,int a,int b){return lo(hi(v,a),b);}
inline bool same(Rect a,Rect b){return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h;}
inline bool contains(Rect r,int x,int y){return r.w>0 && r.h>0 && uint32_t(x)-uint32_t(r.x)<uint32_t(r.w) && uint32_t(y)-uint32_t(r.y)<uint32_t(r.h);}
inline bool bounded(Rect r,int w,int h){return r.x>=0 && r.y>=0 && r.w>0 && r.h>0 && r.x<=w && r.y<=h && r.w<=w-r.x && r.h<=h-r.y;}
inline bool captureOK(unsigned c){return c==Move || (c<=15 && (c&3)!=3 && (c&12)!=12);}
inline Rect maxBox(Rect r){return {r.x+r.w-60,r.y+4,26,21};}
inline Rect closeBox(Rect r){return {r.x+r.w-30,r.y+4,26,21};}
inline Rect minBox(Rect r){return {r.x+r.w-90,r.y+4,26,21};}
inline Rect desktopButton(const WmRequest& q){auto b=app::desktop::Layout({q.width,q.height,PIXEL_XRGB8888}).desktopButton();return {b.x,b.y,b.w,b.h};}
inline Rect taskButton(const WmRequest& q,unsigned slot){unsigned mask=0;for(unsigned i=0;i<q.count;++i)mask|=1u<<q.rows[i].slot;auto b=app::desktop::Layout({q.width,q.height,PIXEL_XRGB8888}).taskButtonFor(mask,slot);return {b.x,b.y,b.w,b.h};}
inline Rect full(const WmRequest& q){return {0,0,int(q.width),int(q.barY)};}
inline const WmRow* row(const WmRequest& q,unsigned slot){for(unsigned i=0;i<q.count;++i)if(q.rows[i].slot==slot)return &q.rows[i];return nullptr;}
// Leave a usable part of the title bar on screen, including after restore.
constexpr int VisibleTitle=100, VisibleHeight=24, AboveTop=8;
inline bool visibleFrame(const WmRequest& q,Rect r){
    return r.w>0 && r.h>0 && r.w<=int(q.width) && r.h<=int(q.barY) &&
           r.x>=lo(VisibleTitle,r.w)-r.w && r.x<=int(q.width)-lo(VisibleTitle,r.w) &&
           r.y>=-AboveTop && r.y<=int(q.barY)-lo(VisibleHeight,r.h);
}
inline bool frameOK(const WmRequest& q,Rect r){return (q.managed?visibleFrame(q,r):bounded(r,int(q.width),int(q.barY))) && r.w>=int(q.minW) && r.h>=int(q.minH);}
inline bool stateOK(const WmRequest& q,const WmState& s){
    return s.maximized<=1 && captureOK(s.capture) && frameOK(q,s.frame) && frameOK(q,s.normal) &&
           same(s.frame,s.maximized?full(q):s.normal) && (!s.capture || (!s.maximized && frameOK(q,s.initial) &&
           s.grabX>=0 && s.grabY>=0 && s.grabX<int(q.width) && s.grabY<int(q.height)));
}
inline bool requestOK(const WmRequest& q){
    if(!q.token || q.width<640 || q.height<480 || q.width>16384 || q.height>16384 || q.barY!=q.height-32 ||
       q.count>WmSlots || q.managed>1 || q.kind<WmPlace || q.kind>WmGeometry)return false;
    if(q.kind==WmRoute){
        unsigned mask=0;
        for(unsigned i=0;i<q.count;++i){const auto& r=q.rows[i];if(r.slot>=WmSlots || (mask&(1u<<r.slot)) || r.flags>3 || !visibleFrame(q,r.frame))return false;mask|=1u<<r.slot;}
        if(!row(q,q.slot))return false;
    } else {
        if(q.minW<220 || q.minH<210 || q.minW>q.width || q.minH>q.barY || q.state.maximized>1)return false;
        if(q.kind==WmPlace){auto r=q.state.normal;return r.x>=-16384 && r.x<=16384 && r.y>=-16384 && r.y<=16384 && r.w>=0 && r.w<=16384 && r.h>=0 && r.h<=16384;}
        if((q.managed && q.slot>=WmSlots) || !stateOK(q,q.state))return false;
    }
    return q.x>=-1 && q.y>=-1 && q.x<int(q.width) && q.y<int(q.height) &&
           (q.key!=K_POINTER || (q.x>=0 && q.y>=0));
}
inline unsigned edge(const WmRequest& q,const WmState& s,int x,int y){
    auto r=s.frame;
    if(s.maximized || !contains(r,x,y) || contains(maxBox(r),x,y) || contains(closeBox(r),x,y) || (q.managed && contains(minBox(r),x,y)))return 0;
    if(x>=r.x+r.w-14 && y>=r.y+r.h-14)return Right|Bottom;
    unsigned e=(x<r.x+5?Left:x>=r.x+r.w-5?Right:0)|(y<r.y+5?Top:y>=r.y+r.h-5?Bottom:0);
    return e?e:y<r.y+28?Move:0;
}
inline unsigned cursorFor(unsigned op){
    switch(op){case Left:case Right:return CURSOR_EW;case Top:case Bottom:return CURSOR_NS;
    case Left|Top:case Right|Bottom:return CURSOR_NWSE;case Right|Top:case Left|Bottom:return CURSOR_NESW;default:return CURSOR_ARROW;}
}
inline void place(const WmRequest& q,WmResponse& r){
    auto& s=r.state;auto& n=s.normal;int w=int(q.width),h=int(q.barY);
    const bool automatic=!n.w || !n.h;
    if(automatic){n.w=lo(w-20,w>=900?760:680);n.h=lo(h-20,q.height>=700?520:460);n.x=(w-n.w)/2;n.y=(h-n.h)/2;}
    n.w=clamp(n.w,int(q.minW),w);n.h=clamp(n.h,int(q.minH),h);n.x=clamp(n.x,0,w-n.w);n.y=clamp(n.y,0,h-n.h);
    if(automatic && q.count && !s.maximized){n.w=clamp(w>=1280 && q.height>=720?680:w-140,int(q.minW),w);n.h=clamp(w>=1280 && q.height>=720?460:h-110,int(q.minH),h);n.x=clamp(90+int(q.count)*22,0,w-n.w);n.y=clamp(64+int(q.count)*18,0,h-n.h);}
    s.frame=s.maximized?full(q):n;
}
inline void route(const WmRequest& q,WmResponse& r){
    const auto& a=*row(q,q.slot);const bool minimized=(a.flags&WmMinimized)!=0,captured=(a.flags&WmCaptured)!=0;
    if(q.key==K_F12){if(!captured)for(unsigned n=1;n<=WmSlots;++n){auto slot=(q.slot+n)%WmSlots;if(row(q,slot)){r.activate=slot;break;}}return;}
    if(q.key!=K_POINTER){r.deliver=!minimized || q.key==K_F10;return;}
    if(captured){r.deliver=1;return;}
    if(q.y>=int(q.barY)){
        if(q.pressed&1){if(contains(desktopButton(q),q.x,q.y)){for(unsigned n=0;n<q.count;++n)r.minimize|=1u<<q.rows[n].slot;}
            else for(unsigned n=0;n<WmSlots;++n)if(row(q,n)&&contains(taskButton(q,n),q.x,q.y)){r.activate=n;break;}}
        return;
    }
    if(q.pressed&3){unsigned hit=WmNone;for(unsigned n=q.count;n;--n){const auto& b=q.rows[n-1];if(!(b.flags&WmMinimized) && contains(b.frame,q.x,q.y)){hit=b.slot;break;}}
        if(hit==WmNone)return;if(hit!=q.slot){r.activate=hit;r.forward=1;return;}}
    r.deliver=!minimized;
}
inline void geometry(const WmRequest& q,WmResponse& r){
    auto& s=r.state;auto& f=s.frame;
    if(q.key==K_F11 || (q.key==K_POINTER && !s.capture && (q.pressed&1) && contains(maxBox(f),q.x,q.y))){
        s.capture=0;s.maximized=!s.maximized;f=s.maximized?full(q):s.normal;
        r.cursor=cursorFor(edge(q,s,q.x,q.y));r.op=s.maximized?GUI_MAXIMIZED:GUI_RESTORED;return;
    }
    if(q.key!=K_POINTER){s.capture=0;return;}
    const int x=q.x,y=q.y;unsigned hover=edge(q,s,x,y);r.cursor=cursorFor(s.capture && (q.buttons&1)?s.capture:hover);
    r.op=GUI_HANDLED;
    if(!s.capture){
        if(!(q.pressed&1))return;
        if(q.managed && contains(minBox(f),x,y)){r.minimize=1u<<q.slot;return;}
        if(contains(closeBox(f),x,y) || (!q.managed && contains(desktopButton(q),x,y))){r.op=GUI_CLOSE;return;}
        if(!contains(f,x,y))return;s.capture=hover;
        if(!s.capture){r.op=GUI_PASS;return;}s.initial=f;s.grabX=x;s.grabY=y;return;
    }
    unsigned op=s.capture;if(!(q.buttons&1))s.capture=0;
    Rect a=s.initial;int dx=x-s.grabX,dy=y-s.grabY;
    if(op==Move){int nx=clamp(a.x+dx,q.managed?VisibleTitle-a.w:0,int(q.width)-(q.managed?VisibleTitle:a.w)),
        ny=clamp(a.y+dy,q.managed?-AboveTop:0,int(q.barY)-(q.managed?VisibleHeight:a.h));
        if(nx==f.x && ny==f.y)return;f.x=nx;f.y=ny;r.op=GUI_MOVED;}
    else {int l=a.x,t=a.y,right=l+a.w,bottom=t+a.h;
        if(q.managed){
            if(op&Left)l=clamp(l+dx,right-int(q.width),lo(right-int(q.minW),int(q.width)-VisibleTitle));
            if(op&Right)right=clamp(right+dx,hi(l+int(q.minW),VisibleTitle),l+int(q.width));
            if(op&Top)t=clamp(t+dy,hi(-AboveTop,bottom-int(q.barY)),lo(bottom-int(q.minH),int(q.barY)-VisibleHeight));
            if(op&Bottom)bottom=clamp(bottom+dy,t+int(q.minH),t+int(q.barY));
        }else{
            if(op&Left)l=clamp(l+dx,0,right-int(q.minW));if(op&Right)right=clamp(right+dx,l+int(q.minW),int(q.width));
            if(op&Top)t=clamp(t+dy,0,bottom-int(q.minH));if(op&Bottom)bottom=clamp(bottom+dy,t+int(q.minH),int(q.barY));
        }
        Rect next{l,t,right-l,bottom-t};if(same(f,next))return;f=next;r.op=GUI_RESIZED;
        if(!s.capture)r.cursor=cursorFor(edge(q,s,x,y));}
    s.normal=f;
}
inline bool plan(const WmRequest& q,WmResponse& r){
    if(!requestOK(q))return false;r={};r.token=q.token;r.kind=q.kind;r.activate=WmNone;r.state=q.state;
    if(q.kind==WmPlace)place(q,r);else if(q.kind==WmRoute)route(q,r);else geometry(q,r);return true;
}
// The kernel authorizes bounded decisions, not the policy algorithm. Validate
// all target slots, input causality, geometry/capture and command combinations
// before mutating the authoritative window registry or drawing anything.
inline bool valid(const WmRequest& q,const WmResponse& r){
    if(!requestOK(q) || q.token!=r.token || q.kind!=r.kind || r.deliver>1 || r.forward>1 || r.activate>WmNone || r.cursor>CURSOR_NESW || r.op>GUI_RESTORED)return false;
    if(q.kind==WmRoute){
        unsigned live=0;for(unsigned i=0;i<q.count;++i)live|=1u<<q.rows[i].slot;
        if((r.minimize&~live) || (r.activate!=WmNone && !row(q,r.activate)) || r.op || r.cursor ||
           (r.deliver && (r.minimize || r.activate!=WmNone || r.forward)) || (r.minimize && r.activate!=WmNone))return false;
        const auto& a=*row(q,q.slot);
        if(r.forward){if(q.key!=K_POINTER || !(q.pressed&3) || q.y>=int(q.barY) || r.activate==WmNone || r.activate==q.slot)return false;
            const auto& b=*row(q,r.activate);if(b.flags&WmMinimized || !contains(b.frame,q.x,q.y))return false;}
        if(r.minimize && (q.key!=K_POINTER || !(q.pressed&1) || !contains(desktopButton(q),q.x,q.y)))return false;
        if(r.activate!=WmNone && (a.flags&WmCaptured || (q.key!=K_F12 && (q.key!=K_POINTER || (!(q.pressed&1) && !r.forward)))))return false;
        return true;
    }
    if(r.deliver || r.forward || r.activate!=WmNone || !stateOK(q,r.state))return false;
    if(q.kind==WmPlace)return !r.minimize && !r.op && !r.cursor && !r.state.capture && r.state.maximized==q.state.maximized;
    if(r.minimize && (!q.managed || q.slot>=WmSlots || r.minimize!=(1u<<q.slot) || q.key!=K_POINTER || !(q.pressed&1) || q.state.capture || !contains(minBox(q.state.frame),q.x,q.y) || r.op!=GUI_HANDLED))return false;
    const auto& a=q.state;const auto& b=r.state;
    if(r.op==GUI_MAXIMIZED || r.op==GUI_RESTORED)return !r.minimize && !b.capture && a.maximized!=b.maximized && b.maximized==(r.op==GUI_MAXIMIZED) && same(a.normal,b.normal) &&
        (q.key==K_F11 || (q.key==K_POINTER && !a.capture && (q.pressed&1) && contains(maxBox(a.frame),q.x,q.y)));
    if(a.maximized!=b.maximized)return false;
    if(r.op==GUI_MOVED || r.op==GUI_RESIZED){if(q.key!=K_POINTER || !a.capture || (r.op==GUI_MOVED)!=(a.capture==Move) || (r.op==GUI_MOVED && (b.frame.w!=a.frame.w || b.frame.h!=a.frame.h)))return false;}
    else if(!same(a.frame,b.frame) || !same(a.normal,b.normal))return false;
    if(b.capture && (q.key!=K_POINTER || (a.capture? (b.capture!=a.capture || !(q.buttons&1)) : (!(q.pressed&1) || !same(b.initial,a.frame) || b.grabX!=q.x || b.grabY!=q.y))))return false;
    if(a.capture && (!same(a.initial,b.initial) || a.grabX!=b.grabX || a.grabY!=b.grabY))return false;
    if(r.op==GUI_CLOSE && (q.key!=K_POINTER || !(q.pressed&1) || a.capture || (!contains(closeBox(a.frame),q.x,q.y) && (q.managed || !contains(desktopButton(q),q.x,q.y)))))return false;
    return true;
}
using Decide=bool (*)(const WmRequest&,WmResponse&);
}
void gui_backend_window_manager(os::wm::Decide);
