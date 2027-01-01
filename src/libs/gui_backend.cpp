#include "core/gui_api.h"
#include "apps/wallpaper.hpp"
#include "apps/taskbar_style.hpp"
#include "apps/ui_theme.hpp"
#include "edit_field.h"
#include "core/windows.hpp"
#include "core/display_protocol.hpp"
#include "core/wm_protocol.hpp"
#ifdef OS_KERNEL_GUI
#include "core/drag_drop.hpp"
#include "core/clipboard_store.hpp"
#include "core/session.hpp"
#include "physical.hpp"
#include "interrupts.hpp"
#endif

namespace {
using namespace os::app;
using Rect=GdiRect;
const OsGdi* g;
int (*event)(Pointer*);
uint32_t (*ownerId)();
void (*logger)(const char*);
#ifdef OS_KERNEL_GUI
os::window::Table* windowTable;
#define windows (*windowTable)
#else
os::window::Table windows;
#endif
os::display_server::Compose composer;
bool compositorFailed;
os::wm::Decide manager;
bool (*managedPanel)(Bar&);
void (*desktopPainter)();
bool (*desktopLauncher)(int,const Pointer*,bool);
bool desktopFresh,desktopRetained;
unsigned panelAccent;
uint32_t panelTime;
bool managerFailed;
int screenW,screenH,barY;
unsigned reserved=os::window::None;
uint32_t pendingOwner;
Pointer pendingPointer;
#ifdef OS_KERNEL_GUI
char* dragData{};
os::drag::Info dragInfo{};
uint32_t dragSource{},dragTarget{},dragDeadline{},pressOwner{};
int pressX{},pressY{};
bool held{},dragStarted{},dropNotice{};
#endif
using os::window::None;
void log(const char* s) {if(logger)logger(s);}
unsigned layer(unsigned i) {return SURFACE_WINDOW+i;}
int minOf(int a,int b) { return a<b?a:b; }
int maxOf(int a,int b) { return a>b?a:b; }
int clamp(int v,int lo,int hi) { return minOf(maxOf(v,lo),hi); }
using namespace os::user;
DisplayRect wire(Rect r){return {r.x,r.y,r.w,r.h};}
Rect nativeRect(DisplayRect r){return {r.x,r.y,r.w,r.h};}
static_assert(os::window::Capacity==WmSlots,"window slot ABI");
bool decide(WmRequest& q,WmResponse& r,bool remote) {
    if(remote && manager) {
        if(manager(q,r))return true;
        if(!managerFailed){log("WM POLICY FALLBACK\r\n");managerFailed=true;}
        manager=nullptr;
    }
    q.token=1;return os::wm::plan(q,r);
}
WmRequest geometryRequest(const GuiWindow& w,unsigned kind) {
    WmRequest q{};q.kind=kind;q.width=w.width;q.height=w.height;q.barY=w.barY;
    q.x=w.pointerX;q.y=w.pointerY;q.minW=w.minW;q.minH=w.minH;q.managed=w.managed;
    q.slot=w.managed?w.plane-SURFACE_WINDOW:WmNone;
    q.state={wire(w.frame),wire(w.placement->normal),wire(w.initial),w.grabX,w.grabY,unsigned(w.capture),unsigned(w.placement->maximized)};
    return q;
}
void applyState(GuiWindow& w,const WmState& s) {
    w.frame=nativeRect(s.frame);w.placement->normal=nativeRect(s.normal);
    w.initial=nativeRect(s.initial);w.grabX=s.grabX;w.grabY=s.grabY;
    w.capture=int(s.capture);w.placement->maximized=int(s.maximized);
}
Rect closeBox(Rect r) {return {r.x+r.w-30,r.y+4,26,21};}
Rect maxBox(Rect r) {return {r.x+r.w-60,r.y+4,26,21};}
Rect minBox(Rect r) {return {r.x+r.w-90,r.y+4,26,21};}
void button(Rect r,const char* text,int active) {
    if (r.w<10 || r.h<12) return;
    theme::buttonBox(g->fill,r.x,r.y,r.w,r.h,active!=0);
    g->label(r.x+5,r.y+(r.h-GUI_FONT_H)/2,r.w-10,active?theme::TextPrimary:theme::TextDisabled,text);
}
void taskbar() {
    g->target(SURFACE_SCREEN);
    ManagedPanel snapshot{};snapshot.focus=windows.focus();
    for(unsigned i=0;i<os::window::Capacity;++i)if(auto* r=windows.at(i)) {
        snapshot.slots|=1u<<i;snapshot.owners[i]=r->owner;
        if(i==snapshot.focus && r->minimized)snapshot.focus=os::window::None;
        static_assert(sizeof snapshot.entries[i].title==sizeof r->title,"window title ABI");
        for(unsigned n=0;n<sizeof r->title;++n)snapshot.entries[i].title[n]=r->title[n];
    }
    if(managedPanel) {
        Bar bar{{unsigned(screenW),unsigned(screenH),PIXEL_XRGB8888},0,panelAccent,-1,-1,Action::Shell,&snapshot};
        if(managedPanel(bar))return;
    }
    g->target(SURFACE_SCREEN);
    const desktop::Layout l({unsigned(screenW),unsigned(screenH),PIXEL_XRGB8888});
    desktop::panelBase(l,panelAccent,g->fill,g->label,panelTime);
    for(unsigned i=0;i<os::window::Capacity;++i)if(snapshot.slots&(1u<<i))
        desktop::panelTask(l,panelAccent,i,snapshot.entries[i].title,i==snapshot.focus,g->fill,g->label,snapshot.slots);
}
// Paint disjoint visible fragments, front to back. No clear-under-window
// flash and no copying occluded pixels even when several windows overlap.
// The display server plans rectangular blits. Resolve only the few pixels
// outside a curved corner against the original z-order, including overlapping
// corners. No framebuffer reads, alpha plane or wallpaper copies are needed.
int cornerInset(const Rect& frame,int y){
    if(frame.w==screenW && frame.h==barY)return 0;
    const int d=minOf(y-frame.y,frame.y+frame.h-1-y);
    return d==0?6:d==1?4:d==2?3:d==3?2:d==4||d==5?1:0;
}
void paintZone(Rect dirty,unsigned depth) {
    if(dirty.w<=0 || dirty.h<=0)return;
    while(depth) {
        unsigned i=windows.atZ(--depth); const auto& r=*windows.at(i);
        if(r.minimized || !r.painted)continue;
        auto visible=r.frame;
        if(dirty.h==1 && theme::aurora()){
            const int inset=cornerInset(visible,dirty.y);
            visible.x+=inset;visible.w-=2*inset;
        }
        Rect q=os::window::intersect(dirty,visible);
        if(!q.w || !q.h)continue;
        g->blit(layer(i),r.source.x+q.x-r.frame.x,r.source.y+q.y-r.frame.y,q.w,q.h,q.x,q.y);
        paintZone({dirty.x,dirty.y,dirty.w,q.y-dirty.y},depth);
        paintZone({dirty.x,q.y+q.h,dirty.w,dirty.y+dirty.h-q.y-q.h},depth);
        paintZone({dirty.x,q.y,q.x-dirty.x,q.h},depth);
        paintZone({q.x+q.w,q.y,dirty.x+dirty.w-q.x-q.w,q.h},depth);
        return;
    }
    g->blit(SURFACE_BACKGROUND,dirty.x,dirty.y,dirty.w,dirty.h,dirty.x,dirty.y);
}
void repaintCorners(Rect dirty){
    if(!theme::aurora())return;
    for(unsigned n=0;n<windows.count();++n){
        const auto& r=*windows.at(windows.atZ(n));
        if(r.minimized || !r.painted)continue;
        const Rect f=r.frame;
        for(int k=0;k<6;++k){
            const int cut=cornerInset(f,f.y+k);
            if(!cut)break;
            for(int side=0;side<4;++side){
                const int x=side&1?f.x+f.w-cut:f.x;
                const int y=side&2?f.y+f.h-1-k:f.y+k;
                const auto q=os::window::intersect(dirty,{x,y,cut,1});
                if(q.w && q.h)paintZone(q,windows.count());
            }
        }
    }
}
void repaint(Rect dirty) {
    const Rect clipped=os::window::intersect(dirty,{0,0,screenW,barY});
    if(!clipped.w || !clipped.h)return;
    g->target(SURFACE_SCREEN);
    if(composer) {
        using namespace os::user;
        DisplayRequest q{};q.width=unsigned(screenW);q.height=unsigned(barY);
        q.dirty={clipped.x,clipped.y,clipped.w,clipped.h};
        for(unsigned n=0;n<windows.count();++n) {
            const auto i=windows.atZ(n);const auto& r=*windows.at(i);
            if(r.minimized || !r.painted)continue;
            const auto intersection=os::window::intersect(clipped,r.frame);
            if(!intersection.w || !intersection.h)continue;
            q.layers[q.count++]={layer(i),
                {r.frame.x,r.frame.y,r.frame.w,r.frame.h},
                {r.source.x,r.source.y,r.source.w,r.source.h}};
        }
        DisplayResponse result{};
        bool complete=true;
        const int bottom=clipped.y+clipped.h;
        for(int top=clipped.y;top<bottom;) {
            int end=bottom;
            if(q.count>4)for(unsigned n=0;n<q.count;++n){const auto f=q.layers[n].frame;if(f.y>top && f.y<end)end=f.y;if(f.y+f.h>top && f.y+f.h<end)end=f.y+f.h;}
            q.dirty.y=top;q.dirty.h=end-top;top=end;
            if(!composer(q,result)){complete=false;break;}
            // Request snapshot and surface ownership stayed frozen during RPC.
            // The broker validated all rectangles before returning success.
            bool ok=true;
            for(unsigned i=0;i<result.count;++i) {
                const auto& c=result.commands[i];
                if(!g->blit(c.plane,c.sx,c.sy,c.w,c.h,c.x,c.y)){ok=false;break;}
            }
            if(!ok){complete=false;break;}
        }
        if(complete){repaintCorners(clipped);return;}
        // A missing, faulting or unresponsive service cannot strand the GUI.
        if(!compositorFailed){log("DISPLAY COMPOSE FALLBACK\r\n");compositorFailed=true;}
        composer=nullptr;
    }
    paintZone(clipped,windows.count());
    repaintCorners(clipped);
}
unsigned modalTarget(unsigned i) {return windows.modalTarget(i);}
void activate(unsigned i) {
    i=modalTarget(i);
    auto* r=windows.at(i); if(!r)return;
    const bool hidden=r->minimized;
    if(i==windows.focus() && !hidden)return;
    windows.raise(i); repaint(r->frame); taskbar(); g->cursorShape(CURSOR_ARROW);
    log(hidden?"WM RESTORE\r\n":"WM FOCUS\r\n");
}
void minimize(unsigned i) {
    auto* r=windows.at(i); if(!r || r->minimized || r->modalParent || modalTarget(i)!=i)return;
    windows.minimize(i); repaint(r->frame); taskbar(); log("WM MINIMIZE\r\n");
}
void host(uint32_t (*id)(),void (*report)(const char*)) {ownerId=id; logger=report;}
unsigned count() {return windows.count();}
int owns(uint32_t pid) {return windows.find(pid)!=None;}
int focused(uint32_t pid) {const auto i=windows.find(pid); return i!=None && i==windows.focus();}
int reserve() {
    if(!windows.count() || reserved!=None)return 0;
    const auto i=windows.vacant(); if(i==None)return 0;
    const bool ok=g->prepareWindow || g->target(layer(i))!=0;
    g->target(SURFACE_SCREEN); if(ok)reserved=i;
    return ok;
}
void cancelReserve() {if(reserved!=None){g->dropWindow(layer(reserved));reserved=None;}}
void remove(uint32_t pid) {
    const auto i=windows.find(pid); if(i==None)return;
    const Rect old=windows.at(i)->frame;
    const uint32_t parent=windows.at(i)->modalParent;const bool wasFocused=windows.focus()==i;
    if(pendingOwner==pid)pendingOwner=0;
#ifdef OS_KERNEL_GUI
    os::drag::detach(pid);
#endif
    windows.remove(i); g->target(SURFACE_SCREEN); g->dropWindow(layer(i));
    if(parent && wasFocused && windows.find(parent)!=None)activate(windows.find(parent));
    repaint(old); taskbar();
    // Refresh the Files listing when a document may have been saved.
    for(unsigned n=0;n<windows.count();++n)if(auto* r=windows.at(windows.atZ(n)))r->refresh=true;
    g->cursorShape(CURSOR_ARROW); log("WM CLOSE\r\n");
}
int pending(uint32_t pid,Pointer* p) {
    auto* r=windows.at(windows.find(pid)); if(!r || !focused(pid))return 0;
    #ifdef OS_KERNEL_GUI
    if(dragTarget==pid && dropNotice){
        dropNotice=false;if(p){*p={};p->x=dragInfo.x;p->y=dragInfo.y;}return K_DROP;
    }
#endif
    if(pendingOwner==pid){if(p)*p=pendingPointer;pendingOwner=0;return K_POINTER;}
    if(r->refresh && !r->minimized){r->refresh=false;return K_WINDOW_REFRESH;}
    return 0;
}
int route(uint32_t pid,int key,const Pointer* p) {
    const auto i=windows.find(pid); if(i==None)return 1; if(key==K_SCROLL_UP||key==K_SCROLL_DOWN)return p&&windows.hit(p->x,p->y)==i;
    // Start is an application launcher, not a minimize-all command. Route
    // the left click through the same retained Desktop broker as its menus.
    if(desktopLauncher&&key==K_POINTER&&p&&(p->pressed&1)&&!windows.at(i)->capture&&
        desktop::Layout({unsigned(screenW),unsigned(screenH),PIXEL_XRGB8888}).desktopButton().contains(p->x,p->y)){
        if(desktopLauncher(K_START,p,true))return 0;
    }
    WmRequest q{};q.kind=WmRoute;q.width=screenW;q.height=screenH;q.barY=barY;
    q.slot=i;q.key=key==K_POINTER && !p?0:key;q.x=q.y=-1;
    if(q.key==K_POINTER){q.x=p->x;q.y=p->y;q.buttons=p->buttons&PointerButtons;q.pressed=p->pressed;}
    for(unsigned n=0;n<windows.count();++n){const auto j=windows.atZ(n);const auto& row=*windows.at(j);
        // A blocked modal owner resolves back to its dialog. Exclude that
        // alias from the keyboard cycle so F12 can actually leave the dialog.
        if(key==K_F12 && modalTarget(j)!=j)continue;
        q.rows[q.count++]={j,unsigned(row.minimized?WmMinimized:0)|unsigned(row.capture?WmCaptured:0),wire(row.frame)};}
    // Only policy-changing input needs an RPC. Ordinary keys/motion do not
    // change the active window; keep delivery to the existing owner local.
    WmResponse r{};if(!decide(q,r,key==K_F12 || (key==K_POINTER && p && (p->pressed&3))))return 0;
    // The document broker coalesces refresh notifications even for an
    // inactive Files client. Dismiss its local popup after a press routed
    // outside the owner or a keyboard focus change, before it can dispatch
    // a command on the next focus. Native clients use WinDismissPopup.
    if(!r.deliver && ((key==K_POINTER && p && (p->pressed&3)) || key==K_F12))
        if(auto* previous=windows.at(i))previous->fileChanged=true;
    for(unsigned j=0;j<WmSlots;++j)if(r.minimize&(1u<<j))minimize(j);
    if(r.activate!=WmNone){const auto target=modalTarget(r.activate);activate(target);if(r.forward && target==r.activate){pendingOwner=windows.at(target)->owner;pendingPointer=*p;}}
    if(desktopLauncher){
        const bool desktop=key==K_POINTER && p && p->y<barY &&
            !windows.at(i)->capture && windows.hit(p->x,p->y)==None;
        if(desktopLauncher(key,p,desktop && (!(p->pressed&1) || !r.deliver)))return 0;
    }
    return int(r.deliver);
}
void background(GuiWindow& w) {
    if(desktopPainter)desktopPainter();
#ifndef OS_KERNEL_GUI
    else desktop::wallpaper(*g,desktop::Layout({unsigned(w.width),unsigned(w.height),PIXEL_XRGB8888}));
#else
    else g->fill(0,0,w.width,w.barY,0x14283d);
#endif
}
void singlePanel(GuiWindow& w) {
    const desktop::Layout l({unsigned(w.width),unsigned(w.height),PIXEL_XRGB8888});
    desktop::panelBase(l,panelAccent,g->fill,g->label,panelTime);
    desktop::panelTask(l,panelAccent,0,w.title?w.title:"Applications",true,g->fill,g->label);
}
int openWindow(GuiWindow* out,GuiPlacement* p,VideoMode mode,unsigned accent,const char* name,int minW,int minH) {
    if (!out || !p || !name || mode.width<640 || mode.height<480 || mode.width>16384 || mode.height>16384 ||
        minW<220 || minH<210 || unsigned(minW)>mode.width || unsigned(minH)>mode.height-32) return 0;
    GuiWindow& w=*out;
    w={};
    w.pointerX=w.pointerY=-1;
    g->cursorShape(CURSOR_ARROW);
    w.width=int(mode.width); w.height=int(mode.height); w.barY=desktop::Layout(mode).barY;
    screenW=w.width;screenH=w.height;barY=w.barY;
    w.plane=SURFACE_WINDOW;
    w.minW=minW; w.minH=minH; w.placement=p; w.title=name; w.accent=desktop::color(accent);
    const auto home=desktop::Layout(mode).desktopButton();
    w.desktopButton={home.x,home.y,home.w,home.h};
    panelAccent=accent;
    const auto pid=ownerId?ownerId():0;
    if(pid && windows.count()) {
        if(reserved==None || reserved!=windows.vacant())return 0;
        auto q=geometryRequest(w,WmPlace);q.count=windows.count();WmResponse reply{};
        if(!decide(q,reply,true)){cancelReserve();return 0;}applyState(w,reply.state);
        if(g->prepareWindow && !g->prepareWindow(layer(reserved),w.frame.x,w.frame.y,w.frame.w,w.frame.h)){
            cancelReserve();return 0;
        }
        const auto i=windows.add(pid,w.frame,name);
        if(i==None){cancelReserve();return 0;}
        w.managed=1; w.cached=1; w.plane=layer(i); reserved=None;
        taskbar(); log("WM OPEN\r\n"); return 1;
    }
    auto q=geometryRequest(w,WmPlace);WmResponse reply{};
    if(!decide(q,reply,false))return 0;applyState(w,reply.state);
    w.cached=(!g->prepareWindow || g->prepareWindow(SURFACE_WINDOW,w.frame.x,w.frame.y,w.frame.w,w.frame.h)) &&
        g->target(SURFACE_WINDOW) && g->target(SURFACE_BACKGROUND);
    if (w.cached) {
        if(pid){ WmResponse remote{}; if(decide(q,remote,true) && os::wm::same(remote.state.frame,reply.state.frame))applyState(w,remote.state); }
        if(desktopFresh)desktopRetained=g->blit(SURFACE_SCREEN,0,0,w.width,w.barY,0,0);
        if(!desktopRetained){background(w);desktopRetained=true;}
        g->target(SURFACE_SCREEN);
        w.cached=g->blit(SURFACE_BACKGROUND,0,0,w.width,w.barY,0,0);
    } else {desktopRetained=false;g->target(SURFACE_SCREEN);}
    if(pid && w.cached) {
        screenW=w.width;screenH=w.height;barY=w.barY;
        const auto i=windows.add(pid,w.frame,name);
        if(i!=None){w.managed=1;w.plane=layer(i);taskbar();log("WM OPEN\r\n");}
    }
    if(!w.managed && w.cached)singlePanel(w);
    return 1;
}
// Only the portions uncovered by the new bounds need their background back.
bool expose(Rect a,Rect b) {
    if (!a.w) return true;
    int l=maxOf(a.x,b.x),r=minOf(a.x+a.w,b.x+b.w);
    int t=maxOf(a.y,b.y),bot=minOf(a.y+a.h,b.y+b.h);
    auto strip=[](int x,int y,int w,int h) {
        return w<=0 || h<=0 || g->blit(SURFACE_BACKGROUND,x,y,w,h,x,y);
    };
    if (l>=r || t>=bot) return strip(a.x,a.y,a.w,a.h);
    return strip(a.x,a.y,a.w,t-a.y) && strip(a.x,bot,a.w,a.y+a.h-bot) &&
           strip(a.x,t,l-a.x,bot-t) && strip(r,t,a.x+a.w-r,bot-t);
}
bool compose(GuiWindow& w) {
    const Rect r=w.frame;
    if(w.managed) {
        auto* row=windows.at(w.plane-SURFACE_WINDOW);if(!row)return false;
        Rect old=row->frame;row->frame=r;row->source=w.source;row->painted=true;row->frameless=!w.title;row->themeChanged=false;
        Rect overlap=os::window::intersect(old,r);
        if(!overlap.w || !overlap.h){repaint(old);repaint(r);}
        else {
            // Repaint new bounds once plus only uncovered old strips.
            repaint(r);
            repaint({old.x,old.y,old.w,overlap.y-old.y});
            repaint({old.x,overlap.y+overlap.h,old.w,old.y+old.h-overlap.y-overlap.h});
            repaint({old.x,overlap.y,overlap.x-old.x,overlap.h});
            repaint({overlap.x+overlap.w,overlap.y,old.x+old.w-overlap.x-overlap.w,overlap.h});
        }
        w.shown=r;return true;
    }
    if (!g->blit(SURFACE_WINDOW,w.source.x,w.source.y,r.w,r.h,r.x,r.y) || !expose(w.shown,r)) {
        w.cached=0;
        return false;
    }
    w.shown=r;
    return true;
}
void decorate(Rect r,const char* title,bool managed,bool maximized,unsigned color,bool frameOnly);
void beginColor(GuiWindow* win,unsigned color) {
    GuiWindow& w=*win;
    if(w.cached && g->prepareWindow) {
        // Geometry resize reserved storage before committing the new size.
        // A redraw after movement only rebases the existing compact buffer.
        if(w.managed && (w.source.x!=w.frame.x || w.source.y!=w.frame.y))if(auto* row=windows.at(w.plane-SURFACE_WINDOW))row->painted=false;
        g->prepareWindow(w.plane,w.frame.x,w.frame.y,w.frame.w,w.frame.h);
    }
    if (!w.cached || !g->target(w.plane)) {
        w.cached=0; g->target(SURFACE_SCREEN);
        if (!w.shown.w || w.shown.x!=w.frame.x || w.shown.y!=w.frame.y ||
            w.shown.w!=w.frame.w || w.shown.h!=w.frame.h) {
            // The initial direct window already has the intact desktop under
            // it. On subsequent geometry changes replay the same scene.
            if(!desktopFresh || w.shown.w)background(w);
            singlePanel(w);
        }
    }
    desktopFresh=false;
    decorate(w.frame,w.title,w.managed,w.placement->maximized,color,false);
}
void decorate(Rect r,const char* title,bool managed,bool maximized,unsigned color,bool frameOnly){
    const Rect m=maxBox(r),c=closeBox(r);
    if(!title){
        theme::outline(g->fill,r.x,r.y,r.w,r.h,theme::WindowBorder);
        if(!frameOnly)g->fill(r.x+1,r.y+1,r.w-2,r.h-2,color);
        return;
    }
    if(theme::aurora()){
        // Shared chrome for brokered documents and ordinary user windows.
        const unsigned ink=0x333c49;
        if(!frameOnly)g->fill(r.x,r.y+28,r.w,r.h-28,color);
        theme::gradientV(g->fill,r.x,r.y,r.w,28,theme::WindowTitleTop,theme::WindowTitleBot);
        theme::outline(g->fill,r.x,r.y,r.w,r.h,theme::WindowBorder);
        theme::hline(g->fill,r.x+1,r.y+1,r.w-2,theme::WindowTitleLine);
        g->label(r.x+10,r.y+7,r.w-(managed?110:80),theme::WindowTitleText,title);
        if(managed){
            const auto b=minBox(r);
            g->fill(b.x+8,b.y+10,10,1,ink);
        }
        if(maximized){
            theme::outline(g->fill,m.x+10,m.y+4,9,9,ink);
            g->fill(m.x+7,m.y+7,9,9,theme::WindowTitleMid);
            theme::outline(g->fill,m.x+7,m.y+7,9,9,ink);
        }else theme::outline(g->fill,m.x+8,m.y+5,10,10,ink);
        g->line(c.x+8,c.y+5,c.x+17,c.y+14,ink);
        g->line(c.x+17,c.y+5,c.x+8,c.y+14,ink);
        return;
    }
    // Dusk glass-teal title bar gradient & crisp outer border.
    theme::gradientV(g->fill,r.x+1,r.y+1,r.w-2,27,theme::WindowTitleTop,theme::WindowTitleBot);
    theme::hline(g->fill,r.x+1,r.y+1,r.w-2,theme::WindowTitleLine);
    theme::hline(g->fill,r.x,r.y,r.w,theme::WindowBorder);
    theme::vline(g->fill,r.x,r.y,28,theme::WindowBorder);
    theme::vline(g->fill,r.x+r.w-1,r.y,28,theme::WindowBorder);
    if(!frameOnly)g->fill(r.x,r.y+28,r.w,r.h-28,color);
    theme::vline(g->fill,r.x,r.y+28,r.h-28,theme::WindowBorder);
    theme::vline(g->fill,r.x+r.w-1,r.y+28,r.h-28,theme::WindowBorder);
    theme::hline(g->fill,r.x,r.y+r.h-1,r.w,theme::WindowBorder);
    // Subtle inner light frame for crisp depth.
    if(!frameOnly)theme::vline(g->fill,r.x+1,r.y+28,r.h-30,theme::WindowBorderHi);
    if(!frameOnly)theme::hline(g->fill,r.x+1,r.y+r.h-2,r.w-2,0xd3e2ea);
    g->label(r.x+11,r.y+9,r.w-(managed?110:80),theme::WindowTitleText,title);
    if(managed){
        Rect b=minBox(r);
        theme::gradientV(g->fill,b.x+1,b.y+1,b.w-2,b.h-2,theme::WindowBtnHi,theme::WindowBtnBg);
        theme::outline(g->fill,b.x,b.y,b.w,b.h,theme::WindowBtnBorder);
        g->fill(b.x+7,b.y+14,12,2,0xffffff);
    }
    theme::gradientV(g->fill,m.x+1,m.y+1,m.w-2,m.h-2,theme::WindowBtnHi,theme::WindowBtnBg);
    theme::outline(g->fill,m.x,m.y,m.w,m.h,theme::WindowBtnBorder);
    theme::gradientV(g->fill,c.x+1,c.y+1,c.w-2,c.h-2,theme::CloseBtnHi,theme::CloseBtnBg);
    theme::outline(g->fill,c.x,c.y,c.w,c.h,theme::CloseBtnBorder);
    if (maximized){
        g->fill(m.x+10,m.y+5,10,8,0xe6f3f8);
        g->fill(m.x+11,m.y+7,8,5,theme::WindowBtnBg);
    }else if(!frameOnly)for (int i=3;i<=11;i+=4) g->line(r.x+r.w-i-2,r.y+r.h-3,r.x+r.w-3,r.y+r.h-i-2,theme::BorderDark);
    g->fill(m.x+7,m.y+7,11,9,0xffffff); g->fill(m.x+8,m.y+9,9,6,theme::WindowBtnBg);
    g->line(c.x+9,c.y+6,c.x+16,c.y+13,0xffffff);
    g->line(c.x+16,c.y+6,c.x+9,c.y+13,0xffffff);
    g->line(c.x+10,c.y+6,c.x+17,c.y+13,0xffffff);
    g->line(c.x+17,c.y+6,c.x+10,c.y+13,0xffffff);
}
void begin(GuiWindow* win) {beginColor(win,theme::WindowBody);}
void present(GuiWindow* win) {
    GuiWindow& w=*win;
    g->target(SURFACE_SCREEN);
    w.source=w.frame;
    if (w.cached) compose(w);
    else w.shown=w.frame;
}
int inputCore(GuiWindow* win,int k,const Pointer* p) {
    GuiWindow& w=*win;
    if (k==K_POINTER && p) { w.pointerX=p->x; w.pointerY=p->y; }
    if(!w.title)return GUI_PASS; auto q=geometryRequest(w,WmGeometry);q.key=k==K_POINTER && !p?0:k;
    if(q.key==K_POINTER){q.buttons=p->buttons&PointerButtons;q.pressed=p->pressed;}
    WmResponse r{};
    if(!decide(q,r,w.managed && (k==K_F11 || (!w.capture && k==K_POINTER && p && (p->pressed&1)))))return GUI_PASS;
    if(w.cached && g->prepareWindow && (r.state.frame.w!=w.frame.w || r.state.frame.h!=w.frame.h)){
        const auto f=r.state.frame;
        if(!g->prepareWindow(w.plane,f.x,f.y,f.w,f.h)){
            w.capture=0;g->cursorShape(CURSOR_ARROW);return GUI_HANDLED;
        }
        if(w.managed)if(auto* row=windows.at(w.plane-SURFACE_WINDOW))row->painted=false;
    }
    applyState(w,r.state);g->cursorShape(r.cursor);
    if(r.minimize)minimize(w.plane-SURFACE_WINDOW);
    if(r.op==GUI_MOVED && w.cached && w.source.w==w.frame.w && w.source.h==w.frame.h)compose(w);
    return int(r.op);
}
int input(GuiWindow* w,int k,const Pointer* p) {
    const bool wasCaptured=w->capture!=0;
    int op=inputCore(w,k,p);
    if(w->managed)if(auto* r=windows.at(w->plane-SURFACE_WINDOW)) {
        r->capture=w->capture!=0;
        if(!wasCaptured && w->capture)w->geometryReported=0;
        if(!w->geometryReported && (op==GUI_MOVED || op==GUI_RESIZED)) {
            log(op==GUI_MOVED?"WM MOVED\r\n":"WM RESIZED\r\n");w->geometryReported=1;
        }
    }
    return op;
}
void overlay(GuiWindow* w) {g->target(w->cached?w->plane:SURFACE_SCREEN);}
// Host-only direct application simulation. Guest dialogs run in GUI.LIB.
#ifndef OS_KERNEL_GUI
struct Prompt {
    Rect r,cancel,accept,inspect,box;
    explicit Prompt(Rect w) {
        int width=minOf(w.w-30,460);
        r={w.x+(w.w-width)/2,w.y+(w.h-166)/2,width,166};
        cancel={r.x+r.w-80,r.y+r.h-30,72,23};
        accept={cancel.x-104,cancel.y,96,cancel.h};
        inspect={r.x+12,cancel.y,116,cancel.h};
        box={r.x+12,r.y+72,r.w-24,30};
    }
};
void dialog(const GuiWindow* w,const TuiDialog* p) {
    if (!w || !p) return;
    if(w->managed)g->target(w->plane);
    Prompt l(w->managed?w->source:w->frame);
    Rect r=l.r;
    g->paint({r.x+4,r.y+4,r.w,r.h},0x6f8798);
    g->paint(r,theme::WindowBorder); g->paint({r.x+1,r.y+26,r.w-2,r.h-27},theme::WindowBody);
    theme::gradientV(g->fill,r.x+1,r.y+1,r.w-2,25,theme::WindowTitleTop,theme::WindowTitleBot);
    theme::hline(g->fill,r.x+1,r.y+1,r.w-2,theme::WindowTitleLine);
    g->caption(r.x+9,r.y+8,r.w-18,theme::WindowTitleText,p->title);
    g->caption(r.x+12,r.y+43,r.w-24,theme::TextPrimary,p->message);
    if (p->detail) g->label(r.x+12,r.y+65,r.w-24,theme::TextMuted,p->detail);
    unsigned n;
    if (edit_length(p->edit,&n)) {
        Rect b=l.box; g->paint(b,theme::InputBg);
        theme::outline(g->fill,b.x,b.y,b.w,b.h,theme::BorderSoft);
        unsigned start=first_cell(p->edit,(b.w-12)/GUI_FONT_W);
        g->caption(b.x+6,b.y+10,b.w-12,theme::TextPrimary,p->edit->data+start);
        g->fill(b.x+6+int(p->edit->cursor-start)*GUI_FONT_W,b.y+25,8,1,theme::SelectedRowBar);
    }
    button(l.cancel,"Cancel",1); button(l.accept,p->action,1);
    Rect f=p->acceptFocused?l.accept:l.cancel;
    g->fill(f.x+2,f.y+f.h-3,f.w-4,2,theme::SelectedRowBar);
    if (p->flags&TUI_INSPECT_PATH) button(l.inspect,"Full path F2",1);
    if(w->managed){g->target(SURFACE_SCREEN);repaint(w->frame);}
}
int readDialog(const GuiWindow* w,TuiDialog* p) {
    unsigned n;
    if (!w || !p || (p->edit && !edit_length(p->edit,&n))) return TUI_CANCEL;
    Prompt l(w->frame);
    for (;;) {
        Pointer pt{}; int k=event(&pt);
        if (k==K_ESC || (!p->edit && (k=='n'||k=='N'))) return TUI_CANCEL;
        if (k==K_ENTER) return p->acceptFocused?TUI_ACCEPT:TUI_CANCEL;
        if (k==K_F10 && (p->flags&TUI_ALLOW_POWER)) return TUI_POWER;
        if (!p->edit && (k=='y'||k=='Y')) return TUI_ACCEPT;
        if (k==K_F2 && (p->flags&TUI_INSPECT_PATH)) return TUI_INSPECT;
        if (k==K_POINTER) {
            if (!(pt.pressed&1)) continue;
            if (l.cancel.contains(pt.x,pt.y) || closeBox(w->frame).contains(pt.x,pt.y)) return TUI_CANCEL;
            if (l.accept.contains(pt.x,pt.y)) return TUI_ACCEPT;
            if ((p->flags&TUI_INSPECT_PATH) && l.inspect.contains(pt.x,pt.y)) return TUI_INSPECT;
            if (!p->edit || !l.box.contains(pt.x,pt.y) || !edit_length(p->edit,&n)) continue;
            p->edit->cursor=minOf(int(n),int(first_cell(p->edit,(l.box.w-12)/GUI_FONT_W))+maxOf(0,pt.x-l.box.x-6)/GUI_FONT_W);
            p->acceptFocused=1;
        } else if (k==K_TAB) p->acceptFocused=!p->acceptFocused;
        else if (!p->edit && (k==K_LEFT || k==K_RIGHT)) p->acceptFocused=k==K_LEFT;
        else if (!p->edit || !edit_key(p->edit,k)) continue;
        dialog(w,p);
    }
}
#else
void dialog(const GuiWindow*,const TuiDialog*){}
int readDialog(const GuiWindow*,TuiDialog*){return TUI_CANCEL;}
#endif
}
#ifdef OS_KERNEL_GUI
namespace os::drag {
void clear(){
    if(dragData)x86::release(dragData,memory::Owner::Kernel);
    dragData=nullptr;dragInfo={};dragSource=dragTarget=dragDeadline=0;
    dragStarted=dropNotice=false;
}
void detach(uint32_t pid){if(pid==dragTarget || (pid==dragSource && !dragTarget))clear();}
uint32_t begin(uint32_t owner,const char* data,uint32_t bytes,uint32_t items,int x,int y){
    if(dragTarget && int32_t(x86::timerTicks()-dragDeadline)>=0)clear();
    if(dragData)return user::Busy;
    if(!held || pressOwner!=owner || pressX!=x || pressY!=y || !data || !bytes ||
       bytes>clipboard::MaxBytes || !items || items>clipboard::MaxItems)return user::Denied;
    auto* next=static_cast<char*>(x86::allocate(bytes,memory::Owner::Kernel));
    if(!next)return user::OutOfMemory;
    memcpy(next,data,bytes);
    if(!clipboard::validPaths(reinterpret_cast<const uint8_t*>(next),bytes,items)){
        x86::release(next,memory::Owner::Kernel);return user::BadArgument;
    }
    dragData=next;dragSource=owner;dragInfo={items,bytes,Default,fileRevision(),x,y};
    log("DRAG ARMED\r\n");return user::Ok;
}
uint32_t control(uint32_t pid,const Request& r,bool desktopClient){
    const uint32_t owner=desktopClient?Desktop:pid;
    if(dragTarget && int32_t(x86::timerTicks()-dragDeadline)>=0)clear();
    if(r.op==Register){
        auto* row=windows.at(windows.find(pid));if(!row)return user::Denied;
        row->dropTarget=true;return user::Ok;
    }
    if(r.op==Begin)return begin(owner,reinterpret_cast<const char*>(r.data),r.bytes,r.items,r.x,r.y);
    if(r.op==Cancel){if(owner!=dragSource && owner!=dragTarget)return user::Denied;clear();return user::Ok;}
    if(!dragData || dragTarget!=owner)return user::Empty;
    if(fileRevision()!=dragInfo.revision){clear();return uint32_t(Error::conflict);}
    if(r.op==Query){*reinterpret_cast<Info*>(r.out)=dragInfo;return user::Ok;}
    if(r.op==Take){
        if(r.bytes<dragInfo.bytes)return user::BadArgument;
        memcpy(reinterpret_cast<void*>(r.data),dragData,dragInfo.bytes);
        *reinterpret_cast<Info*>(r.out)=dragInfo;clear();return user::Ok;
    }
    return user::BadArgument;
}
int input(int key,const Pointer& p,bool managed){
    if(dragTarget && int32_t(x86::timerTicks()-dragDeadline)>=0)clear();
    if(key!=K_POINTER){
        if(key==K_ESC && dragData && !dragTarget){clear();held=false;log("DRAG CANCEL\r\n");return -1;}
        return 0;
    }
    const bool down=(p.buttons&1)!=0;
    if(p.pressed&1){
        auto slot=managed?windows.hit(p.x,p.y):None;
        pressOwner=slot==None?Desktop:windows.at(slot)->owner;
        // Do not arm a drag on a hidden/modal-blocked client or window chrome.
        if(slot!=None){const auto& row=*windows.at(slot);
            if(modalTarget(slot)!=slot || row.capture || p.y<row.frame.y+28 || p.x<=row.frame.x ||
               p.x>=row.frame.x+row.frame.w-1 || p.y>=row.frame.y+row.frame.h-1)pressOwner=0;}
        if(managed && p.y>=barY)pressOwner=0;
        pressX=p.x;pressY=p.y;
    }
    held=down;
    if(!dragData || dragTarget)return 0;
    if(!dragStarted && moved(p.x,p.y,dragInfo.x,dragInfo.y)){
        dragStarted=true;log("DRAG START\r\n");
    }
    if(down)return dragStarted?-1:0;
    if(!dragStarted){clear();return 0;}
    if(fileRevision()!=dragInfo.revision){clear();log("DRAG STALE\r\n");return -1;}
    dragInfo.effect=effect(p.buttons);dragInfo.x=p.x;dragInfo.y=p.y;
    const auto slot=managed?windows.hit(p.x,p.y):None;
    if(managed && p.y>=barY){clear();return -1;}
    if(slot!=None){
        const auto* row=windows.at(slot);
        if(!row->dropTarget || modalTarget(slot)!=slot || row->capture || p.y<row->frame.y+28 ||
           p.x<=row->frame.x || p.x>=row->frame.x+row->frame.w-1 || p.y>=row->frame.y+row->frame.h-1){
            clear();log("DRAG REJECTED\r\n");return -1;
        }
        dragTarget=row->owner;dropNotice=true;dragDeadline=x86::timerTicks()+1000;
        activate(slot);log("DRAG DROP WINDOW\r\n");return -1;
    }
    dragTarget=Desktop;dragDeadline=x86::timerTicks()+1000;
    log("DRAG DROP DESKTOP\r\n");
    if(!managed)return K_DROP;
    if(!desktopLauncher || !desktopLauncher(K_DROP,&p,true))clear();
    return -1;
}
}
#endif
#ifdef OS_KERNEL_GUI
void gui_backend_window_table(os::window::Table* table){windowTable=table;}
#endif
void gui_backend_set_modal(uint32_t child,uint32_t parent){windows.setModal(windows.find(child),parent);}
extern "C" int gui_backend_main(const OsGdi* graphics,int (*next)(Pointer*),OsGui* out) {
    if (!gdi_valid(graphics) || !next || !out || out->abi!=OS_GUI_ABI || out->bytes!=sizeof(*out)) return 0;
    g=graphics; event=next;
    windows={};reserved=None;pendingOwner=0;ownerId=nullptr;logger=nullptr;composer=nullptr;compositorFailed=false;manager=nullptr;managerFailed=false;managedPanel=nullptr;
    desktopRetained=false;desktopFresh=false;desktopPainter=nullptr;
    *out={OS_GUI_ABI,sizeof(*out),openWindow,input,begin,present,button,dialog,readDialog,host,count,owns,focused,route,pending,reserve,cancelReserve,remove,overlay};
    return 1;
}

// Commit a partial update without changing the cached source coordinates.
extern "C" void gui_backend_commit_overlay(GuiWindow* w) {
    if(!w)return;
    g->target(SURFACE_SCREEN);
    if(w->cached)compose(*w);
}

extern "C" void gui_backend_commit_damage(GuiWindow* w,GdiRect r) {
    if(!w || !w->cached || !w->managed)return;
    repaint({w->frame.x+1+r.x,w->frame.y+gui_client_top(w)+r.y,r.w,r.h});
}
void gui_backend_composer(os::display_server::Compose callback) {
    composer=callback;compositorFailed=false;
}
void gui_backend_window_manager(os::wm::Decide callback) {
    manager=callback;managerFailed=false;
}

void os::app::gui_backend_clock(uint32_t time) {panelTime=time;}
void os::app::gui_backend_launch_notice(const char* message) {
    if(!g || !message || screenW<320 || !barY)return;
    // No task, window or backing allocation is needed to report exhaustion.
    g->target(SURFACE_SCREEN);
    const int width=screenW-200;
    g->fill(49,barY+1,width-49,31,0x71343d);
    g->label(57,barY+8,width-64,0xffffff,message);
}
void os::app::gui_backend_panel(bool (*render)(Bar&)) {managedPanel=render;}
void os::app::gui_backend_desktop(void (*paint)(),bool fresh) {
    desktopPainter=paint;desktopFresh=fresh;desktopRetained=false;
}
void os::app::gui_backend_desktop_launch(bool (*launch)(int,const Pointer*,bool)) {desktopLauncher=launch;}
void os::app::gui_backend_theme_changed(void (*paint)()){
    if(!g || !paint)return;
    // Restyle retained title bars even for minimized or non-document clients.
    // The source plane may still have its pre-drag origin.
    for(unsigned n=0;n<windows.count();++n){
        const auto i=windows.atZ(n);auto& row=*windows.at(i);
        row.themeChanged=true;
        if(row.painted && g->target(layer(i)))
            decorate(row.source,row.frameless?nullptr:row.title,true,
                row.frame.w==screenW && row.frame.h==barY,0,true);
    }
    g->target(SURFACE_SCREEN);
    if(desktopRetained)gui_backend_desktop_update(paint,{},{});
    else {
        g->target(SURFACE_SCREEN);
        paint();
    }
    if(windows.count())taskbar();
    else {
        const desktop::Layout l({unsigned(screenW),unsigned(screenH),PIXEL_XRGB8888});
        desktop::panelBase(l,panelAccent,g->fill,g->label,panelTime);
    }
    gui_backend_refresh();
}
void os::app::gui_backend_refresh(uint32_t except) {
    for(unsigned n=0;n<windows.count();++n)if(auto* r=windows.at(windows.atZ(n)))if(r->owner!=except)r->refresh=true;
}
void os::app::gui_backend_file_changed(){
    const auto owner=ownerId?ownerId():0;
    for(unsigned n=0;n<windows.count();++n)if(auto* r=windows.at(windows.atZ(n)))
        if(r->owner!=owner)r->fileChanged=true;
}
bool os::app::gui_backend_file_pending(uint32_t owner){
    const auto* r=windows.at(windows.find(owner));return r && !r->minimized && r->fileChanged;
}
bool os::app::gui_backend_theme_pending(uint32_t owner){
    const auto* r=windows.at(windows.find(owner));return r && !r->minimized && r->themeChanged;
}
bool os::app::gui_backend_take_refresh(uint32_t owner){
    auto* r=windows.at(windows.find(owner));
    if(!r || r->minimized || (!r->fileChanged && !r->themeChanged))return false;
    r->themeChanged=false;r->fileChanged=false;r->refresh=false;return true;
}
void os::app::gui_backend_desktop_update(void (*paint)(),GdiRect oldItem,GdiRect newItem) {
    if(!desktopRetained || !g->target(SURFACE_BACKGROUND))return;
    paint();g->target(SURFACE_SCREEN);
    if(oldItem.w){repaint(oldItem);repaint(newItem);}
    else repaint({0,0,screenW,barY});
}
void os::app::gui_backend_begin_color(GuiWindow* win,unsigned color) {beginColor(win,color);}
void os::app::gui_backend_title(GuiWindow* win,const char* title) {
    win->title=title;
    if(win->managed && windows.title(win->plane-SURFACE_WINDOW,title))taskbar();
}
bool os::app::gui_backend_restore_desktop() {
    return desktopRetained && g->target(SURFACE_SCREEN) &&
        g->blit(SURFACE_BACKGROUND,0,0,screenW,barY,0,0);
}
