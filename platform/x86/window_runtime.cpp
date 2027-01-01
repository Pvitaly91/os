#include "core/hal.hpp"
#include "window_runtime.hpp"
#include "task_runtime.hpp"
#include "shared_runtime.hpp"
#include "physical.hpp"
#include "surface_runtime.hpp"
#include "interrupts.hpp"
#include "machine.h"
#include "core/ipc.hpp"
#include "core/window_mailbox.hpp"
#include "core/tasks.hpp"
#include "core/windows.hpp"
#include <string.h>

inline void* operator new(size_t,void* p) noexcept {return p;}
namespace os::x86 {
namespace {
using namespace user;
struct Client {
    uint32_t pid,handle;
    GuiWindow win;
    GuiPlacement placement;
    char title[WindowTitleBytes];
    window::Mailbox events;
    bool focused,firstPaint;
    SurfaceLease surface;
    WindowInfo info() const {
        return {handle,unsigned(win.frame.w-2),unsigned(gui_client_height(&win)),unsigned(focused)};
    }
};
static_assert(sizeof(Client)<=4096,"bounded kernel mailbox");
Client* clients[window::Capacity];
uint32_t serialNo;
Client* find(uint32_t pid) {
    for(auto* c:clients) if(c && c->pid==pid)return c;
    return nullptr;
}
Client* owned(uint32_t handle) {
    auto* c=find(currentTask());
    return c && c->handle==handle?c:nullptr;
}
void post(Client& c,uint32_t kind,uint32_t key=0,const Pointer* p=nullptr) {
    WindowEvent e{}; e.kind=kind; e.key=key; e.info=c.info();
    if(p) {
        e.x=p->x-c.win.frame.x-1; e.y=p->y-c.win.frame.y-gui_client_top(&c.win);
        e.buttons=p->buttons; e.pressed=p->pressed;
    }
    c.events.post(e);
    wakeIpc(c.pid);
}
void syncFocus(const app::Services& api) {
    for(auto* c:clients) if(c) {
        bool focus=api.gui->focused(c->pid)!=0;
        if(c->focused!=focus){c->focused=focus;post(*c,WinFocus);}
    }
}
void frame(Client& c,const app::Services& api) {
    c.surface.synced=false;clearSurfaceBinding(c.surface,false);api.gui->begin(&c.win);
    api.gui->present(&c.win);
}
}
bool windowPending(uint32_t pid) {auto* c=find(pid);return c && c->events.pending();}
bool requestWindowClose(uint32_t pid){auto* c=find(pid);if(!c)return false;post(*c,WinClose);return true;}
bool userWindowFocused(const app::Services& api) {
    for(auto* c:clients) if(c && api.gui->focused(c->pid))return true;
    return false;
}
bool windowsIdle() {
    for(auto* c:clients)if(c)return false;
    return true;
}
uint32_t createWindow(const app::Services& api,const app::Session& s,const char* title,
                      uint32_t w,uint32_t h,WindowInfo& out) {
    UserContext context{};
    const bool launcher=userContext(context)&&context.program==module::Id::AppManager;
    if(!api.gui || !api.display->upload || (!launcher && !api.gui->count()) || s.mode.format!=PIXEL_XRGB8888)return Unavailable;
    if(!*title || w<218 || h<181 || w>s.mode.width-2 || h>s.mode.height-61)return BadArgument;
    const auto pid=currentTask();
    if(find(pid))return Busy;
    if(serialNo==0x7fffffff)return Unavailable;
    unsigned i=0;while(i<window::Capacity && clients[i])++i;
    if(i==window::Capacity || api.gui->count()>=window::Capacity)return WindowLimit;
    auto* mem=allocate(sizeof(Client),memory::Owner::Kernel);
    if(!mem)return OutOfMemory;
    auto* c=new(mem) Client{};
    c->pid=pid; c->handle=++serialNo;
    memcpy(c->title,title,strlen(title)+1);
    windowCursor(false);
    if(api.gui->count() && !api.gui->reserve()) {release(c,memory::Owner::Kernel);return OutOfMemory;}
    if(launcher)c->placement.normal={8,int(s.mode.height)-32-int(h)-6,int(w)+2,int(h)+2};
    if(!api.gui->open(&c->win,&c->placement,s.mode,s.prefs.accent,c->title,220,210)) {
        api.gui->cancelReserve();release(c,memory::Owner::Kernel);return Unavailable;
    }
    auto& r=c->win.frame;
    r.w=int(w)+2;r.h=int(h)+29;
    if(const auto parent=modalOwner(pid)){r.x=(c->win.width-r.w)/2;r.y=(c->win.barY-r.h)/2;gui_backend_set_modal(pid,parent);}
    else {
        // The launcher opens directly above the taskbar.
        if(launcher){
            c->win.title=nullptr;r.h=int(h)+2;r.x=8;r.y=c->win.barY-r.h-4;if(r.y<0)r.y=0;
        }
    }
    if(!c->win.managed){api.gui->remove(pid);release(c,memory::Owner::Kernel);return Unavailable;}
    if(r.x+r.w>c->win.width)r.x=c->win.width-r.w;
    if(r.y+r.h>c->win.barY)r.y=c->win.barY-r.h;
    // The requested client size may differ from the initial WM placement.
    // Reserve its actual backing before exposing the handle or drawing.
    if(api.display->prepareWindow && !api.display->prepareWindow(c->win.plane,r.x,r.y,r.w,r.h)){
        api.gui->remove(pid);release(c,memory::Owner::Kernel);syncFocus(api);return OutOfMemory;
    }
    c->placement.normal=r;
    clients[i]=c;
    c->focused=true;
    if(launcher){
        // Compose only after the first client image is ready. No blank
        // intermediate window is ever copied into the visible desktop.
        c->firstPaint=true;api.gui->begin(&c->win);c->win.source=r;
        api.gdi->target(SURFACE_SCREEN);
    }else frame(*c,api);
    syncFocus(api);
    out=c->info();
    return Ok;
}
uint32_t queryWindow(uint32_t handle,WindowInfo& out) {
    auto* c=owned(handle);if(!c)return Denied;
    out=c->info();return Ok;
}
uint32_t presentWindow(const app::Services& api,const WindowPresentRequest& r) {
    auto* c=owned(r.handle);if(!c)return Denied;
    const auto info=c->info();
    if(r.width!=info.width || r.height!=info.height)return BadArgument;
    SharedRecord view{};
    auto rc=sharedInfo(r.shared,view);
    if(rc!=Ok)return rc;
    if(view.owner!=c->pid || !(view.mapped&SharedRead))return Denied;
    if(r.height>view.bytes/4/r.width)return BadArgument;
    // Revalidate every time. The current CR3 and the mapping remain stable
    // through upload. No user VA is stored by the compositor.
    windowCursor(false);
    c->surface.synced=false;clearSurfaceBinding(c->surface,false);++c->surface.legacy;api.gui->begin(&c->win);
    const auto& q=c->win.frame;
    const int ok=api.display->upload(q.x+1,q.y+gui_client_top(&c->win),r.width,r.height,reinterpret_cast<const uint32_t*>(view.address));
    api.gui->present(&c->win);
    windowCursor(true);
    if(ok){c->firstPaint=false;windowOpened();}
    return ok?Ok:Unavailable;
}
uint32_t windowSurface(const app::Services& api,Call call,uint32_t window,uint32_t token,const SurfaceSubmitRequest* r,SurfaceView* out) {
    auto* c=owned(window);if(!c)return Denied;
    if(call==Call::SurfaceRelease)return releaseSurface(c->surface,token);
    if(call==Call::SurfaceAcquire){
        const auto rc=acquireSurface(c->surface,c->win,api,false,false,*out);
        windowLaunchFailure(rc);return rc;
    }
    const auto rc=submitSurface(c->surface,c->win,api,true,*r);
    if(rc==Ok){
        if(c->firstPaint){c->firstPaint=false;api.gui->present(&c->win);}
        else gui_backend_commit_damage(&c->win,{int(r->x),int(r->y),int(r->w),int(r->h)});
        windowCursor(true);windowOpened();
    }
    else windowLaunchFailure(rc);
    return rc;
}
uint32_t readWindow(uint32_t handle,uint32_t timeout,WindowEvent& out) {
    if(timeout!=WindowForever && timeout>0x7fffffffu)return BadArgument;
    auto* c=owned(handle);if(!c)return Denied;
    // A client may intentionally wait before painting. An event-ready window
    // is also a completed initialization, not a blocked launch transaction.
    windowOpened();
    const auto deadline=hal::ticks()+timeout;
    while(!c->events.pending()) {
        if(!timeout)return Empty;
        if(timeout!=WindowForever && task::due(hal::ticks(),deadline))return Timeout;
        if(!waitIpc(deadline,timeout==WindowForever))return Interrupted;
    }
    return c->events.pop(out);
}
void detachWindow(uint32_t pid,const app::Services& api) {
    for(auto& c:clients)if(c && c->pid==pid) {
        windowCursor(false);
        clearSurfaceBinding(c->surface,false);api.gui->remove(pid);
        detachSurface(c->surface,pid);auto* old=c;c=nullptr;
        if(old->events.lost){logNumber("WINDOW INPUT LOST pid=",pid);logNumber(" events=",old->events.lost);serial("\r\n");}
        release(old,memory::Owner::Kernel);
        syncFocus(api);return;
    }
}
uint32_t closeWindow(const app::Services& api,uint32_t handle) {
    if(!owned(handle))return Denied;
    detachWindow(currentTask(),api);return Ok;
}
void pumpWindows(const app::Services& api) {
    if(windowsIdle())return;
    syncFocus(api);
    for(unsigned n=0;n<16;++n) {
        Client* c=nullptr;
        for(auto* entry:clients)if(entry && entry->focused){c=entry;break;}
        if(!c)return;
        windowCursor(false);
        Pointer p{};
        const int k=pollWindowInput(c->pid,p);
        if(!k){windowCursor(true);return;}
        if(k<0){if(p.pressed&3)post(*c,WinDismissPopup);syncFocus(api);continue;}
        if(k==K_DROP){post(*c,WinDrop,0,&p);continue;}
        auto& w=c->win;
        const auto op=api.gui->input(&w,k,&p);
        if(op==GUI_CLOSE || k==K_ESC || k==K_F10)post(*c,WinClose,k);
        else if(op==GUI_RESIZED || op==GUI_MAXIMIZED || op==GUI_RESTORED) {
            frame(*c,api);post(*c,WinResize);
        } else if(op==GUI_MOVED)post(*c,WinMove);

        else if(k==K_POINTER && !w.capture && p.x>w.frame.x && p.y>=w.frame.y+gui_client_top(&w) &&
                p.x<w.frame.x+w.frame.w-1 && p.y<w.frame.y+w.frame.h-1)
            post(*c,WinPointer,0,&p);
        else if(k==K_POINTER && (p.pressed&3))post(*c,WinDismissPopup);
        else if(op==GUI_PASS && k!=K_POINTER && k!=K_WINDOW_REFRESH)post(*c,WinKey,k);
        syncFocus(api);
    }
    windowCursor(true);
}
}
