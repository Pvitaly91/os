#include "apps/desktop_items.hpp"
#include "document_runtime.hpp"
#include "virtual.hpp"
#include "physical.hpp"
#include "surface_runtime.hpp"
#include "core/windows.hpp"
#include "task_runtime.hpp"
#include "apps/file_open.hpp"
#include "core/associations.hpp"
#ifdef OS_UI_METRICS
#include "core/hal_clock.h"
#include "machine.h"
#endif
#include <string.h>
inline void* operator new(size_t,void* p) noexcept {return p;}
namespace os::x86 {
namespace {
using namespace user;
using namespace app;
struct Client {
    uint32_t pid;
    GuiWindow win;
    GuiPlacement placement;
    Pointer pointer;
    int key;
    bool pending,overlay,drawing,submitted;
    SurfaceLease surface;
    GdiRect damage;
#ifdef OS_UI_METRICS
    uint32_t started;
    bool resizing;
    void measure(const char* kind) const {
        const auto elapsed=hal_clock_now()-started;
        logNumber("UI METRIC pid=",pid);serial(kind);logNumber(" us=",elapsed/100u);serial("\r\n");
    }
#endif
    char title[MaxName];
};
static_assert(sizeof(Client)<=4096,"small kernel window record");
Client* clients[window::Capacity];
Client* find(uint32_t pid) {for(auto* c:clients)if(c && c->pid==pid)return c;return nullptr;}
template<class T> bool get(uint32_t p,T& r) {
    if(!vm::userRange(p,sizeof(T),false))return false;
    memcpy(&r,reinterpret_cast<const void*>(p),sizeof(T));return true;
}
template<class T> bool out(uint32_t p) {return vm::userRange(p,sizeof(T),true);}
template<class T> void put(uint32_t p,const T& r) {memcpy(reinterpret_cast<void*>(p),&r,sizeof(T));}
bool string(uint32_t p,char* s,unsigned n) {
    for(unsigned i=0;i<n;++i) {
        if(!vm::userRange(p,1,false))return false;
        if(!(s[i]=*reinterpret_cast<const char*>(p++)))return true;
    }
    return false;
}
void copy(char* dst,const char* src,unsigned cap) {
    unsigned n=0;while(n+1<cap && src && src[n]){dst[n]=src[n];++n;}dst[n]=0;
}
bool path(const char* s,Path& p) {
    unsigned n=0;while(n<MaxPath && s[n])++n;
    return n<MaxPath && (!n || Path::parse(s,p)==Error::ok);
}
DocumentGeometry geometry(const Client& c) {
    const auto& w=c.win;const auto r=w.frame,q=w.source;
    return {r.x,r.y,r.w,r.h,q.x,q.y,q.w,q.h,unsigned(w.cached),w.managed,unsigned(w.capture),unsigned(w.placement->maximized)};
}
bool graphic(const UserContext& ctx) {
    return nativeWindow(*ctx.services,*ctx.session,ctx.program);
}
uint32_t open(const UserContext& ctx,uint32_t arg) {
    if(!out<DocumentGeometry>(arg))return BadAddress;
    if(!graphic(ctx))return Denied;
    if(windowOwner()!=currentTask()) {
        auto* c=find(windowOwner());if(!c || c->drawing)return Denied;
        put(arg,geometry(*c));return Ok;
    }
    if(find(currentTask()))return Busy;
    unsigned i=0;while(i<window::Capacity && clients[i])++i;
    if(i==window::Capacity)return WindowLimit;
    auto* mem=allocate(sizeof(Client),memory::Owner::Kernel);if(!mem)return OutOfMemory;
    auto* c=new(mem) Client{};
    c->pid=currentTask();
    auto& s=*ctx.session;const auto& a=*ctx.services;
    const bool files=ctx.program==module::Id::Manager;
    const bool settings=module::settingsClient(ctx.program);
    const bool popup=files && s.notice && !strcmp(s.notice,desktop::ContextNotice);
    const bool properties=files && s.notice && !strcmp(s.notice,desktop::PropertiesNotice);
    copy(c->title,settings?module::settingsTitle(ctx.program):files?(popup?"Desktop menu":properties?"Properties host":"File manager"):s.browser.selected.drive()?s.browser.selected.name():"Editor",sizeof c->title);
    windowCursor(false);
    if(properties)c->placement.normal={int(s.mode.width-280)/2,int(s.mode.height-242)/2,280,210};
    if(!a.gui->open(&c->win,settings||properties?&c->placement:files?&s.filesWindow:&s.editorWindow,s.mode,s.prefs.accent,c->title,popup||properties?280:settings?540:files?480:400,popup||properties?210:settings?370:files?336:240)) {
        release(c,memory::Owner::Kernel);return Unavailable;
    }
    a.gdi->target(SURFACE_SCREEN);clients[i]=c;
    put(arg,geometry(*c));return Ok;
}
uint32_t draw(const Services& a,Client& c,uint32_t arg) {
    DocumentDraw r;if(!get(arg,r))return BadAddress;
    if(r.rgb>0xffffff || r.x< -16384 || r.x>32768 || r.y< -16384 || r.y>32768 || r.w<0 || r.w>16384 || r.h<0 || r.h>16384)return BadArgument;
    clearSurfaceBinding(c.surface,true);
    auto w=c.win.frame;GdiRect clip{w.x+1,w.y+28,w.w-2,w.h-29};
    // Incremental drawing uses the still-visible retained source after a move.
    const int dx=c.overlay && c.win.cached?c.win.source.x-w.x:0;
    const int dy=c.overlay && c.win.cached?c.win.source.y-w.y:0;
    if(r.kind==DocFill) {
        auto q=window::intersect(clip,{r.x,r.y,r.w,r.h});
        if(!q.w || !q.h)return Ok;
        windowCursor(false);a.gui->overlay(&c.win);q.x+=dx;q.y+=dy;a.gdi->paint(q,r.rgb);
    } else if(r.kind==DocText) {
        char text[256];if(!string(r.text,text,sizeof text))return BadAddress;
        if(r.x<clip.x || r.x>=clip.x+clip.w || r.y<clip.y || r.y+GUI_FONT_H>clip.y+clip.h)return Ok;
        int width=clip.x+clip.w-r.x;if(r.w<width)width=r.w;
        if(width<GUI_FONT_W)return Ok;
        windowCursor(false);a.gui->overlay(&c.win);
        const auto limit=unsigned(width/GUI_FONT_W);
        if(limit<sizeof text && strlen(text)>limit){text[limit]=0;text[limit-1]='>';}
        a.gdi->text(r.x+dx,r.y+dy,r.rgb,text);
    } else return BadArgument;
    ++c.surface.legacy;c.surface.synced=false;a.gdi->target(SURFACE_SCREEN);return Ok;
}
uint32_t overlay(Client& c,uint32_t arg) {
    if(!out<DocumentGeometry>(arg))return BadAddress;
    const auto& w=c.win;
    if(c.overlay)return Busy;
    if(w.shown.w!=w.frame.w || w.shown.h!=w.frame.h ||
       (w.cached && (w.source.w!=w.frame.w || w.source.h!=w.frame.h)))return Unavailable;
    c.overlay=true;c.drawing=true;c.submitted=false;put(arg,geometry(c));return Ok;
}
}
bool prepareSettingsEmbed(uint32_t owner) {
    auto* c=find(owner);if(!c || c->drawing || !c->win.managed)return false;
    clearSurfaceBinding(c->surface,true);
    if(c->surface.token && releaseSurface(c->surface,c->surface.token)!=Ok)return false;
    c->pending=false;return true;
}
void detachSettingsEmbed(uint32_t owner,uint32_t pid) {
    auto* c=find(owner);if(!c)return;
    clearSurfaceBinding(c->surface,true);
    detachSurface(c->surface,pid);c->surface={};
    c->pending=c->overlay=c->drawing=c->submitted=false;
}
void detachDocument(uint32_t pid,const app::Services& a) {
    for(auto& c:clients)if(c && c->pid==pid) {
        windowCursor(false);clearSurfaceBinding(c->surface,false);a.gdi->target(SURFACE_SCREEN);a.gui->remove(pid);
        detachSurface(c->surface,pid);auto* old=c;c=nullptr;release(old,memory::Owner::Kernel);return;
    }
}
uint32_t documentSurface(const UserContext& ctx,Call call,uint32_t window,uint32_t token,const SurfaceSubmitRequest* r,SurfaceView* out) {
    auto* c=find(windowOwner());if(window || !c)return Denied;
    if(call==Call::SurfaceRelease)return releaseSurface(c->surface,token);
    if(!c->drawing || c->submitted)return Busy;
    if(call==Call::SurfaceAcquire)return acquireSurface(c->surface,c->win,*ctx.services,true,c->overlay,*out);
    auto rc=submitSurface(c->surface,c->win,*ctx.services,c->overlay,*r);
    if(rc==Ok){c->submitted=true;c->damage={int(r->x),int(r->y),int(r->w),int(r->h)};}
    return rc;
}
uint32_t documentCall(user::Call call,uint32_t arg,const UserContext& ctx) {
    using namespace user;
    auto& s=*ctx.session;const auto& a=*ctx.services;
    auto* c=find(windowOwner());
    const bool files=ctx.program==module::Id::Manager;
    switch(call) {
    case Call::DocState: {
        if(module::settingsClient(ctx.program))return Denied;
        if(!out<DocumentState>(arg))return BadAddress;
        DocumentState r{};
        copy(r.directory,s.browser.directory.text(),MaxPath);copy(r.selected,s.browser.selected.text(),MaxPath);
        copy(r.clipboard,s.browser.clipboard.text(),MaxPath);copy(r.notice,s.notice,sizeof r.notice);
        r.cursor=s.browser.cursor;r.caller=uint32_t(s.caller);r.width=s.mode.width;r.height=s.mode.height;r.format=s.mode.format;
        r.accent=s.prefs.accent;r.pointerSpeed=s.prefs.pointerSpeed;r.videoMode=s.prefs.videoMode;r.viewOnly=s.openAssociated?2:s.viewOnly;
        r.graphics=graphic(ctx);r.mouse=a.mouse;r.desktop=s.desktop;put(arg,r);return Ok;
    }
    case Call::DocUpdate: {
        if(!files)return Denied;
        DocumentState r; if(!get(arg,r))return BadAddress;
        Path dir,sel,clip;
        if(!path(r.directory,dir)||!path(r.selected,sel)||!path(r.clipboard,clip)||r.viewOnly>1)return BadArgument;
                // Preserve a kernel-issued one-shot desktop dispatch while Files
        // commits the same selected document before executing it.
        s.openAssociated=s.openAssociated && !r.viewOnly && file_open::same(s.browser.selected.text(),sel.text());
        s.browser={dir,r.cursor,sel,clip};s.viewOnly=r.viewOnly!=0;return Ok;
    }
    case Call::DocBind: {
        if(ctx.program!=module::Id::Editor)return Denied;
        BindDocumentRequest r;char name[MaxPath];Path selected;
        if(!get(arg,r)||!string(r.path,name,sizeof name))return BadAddress;
        if(r.readOnly>1 || Path::parse(name,selected)!=Error::ok || selected.root())return BadArgument;
        s.browser.selected=selected;s.viewOnly=r.readOnly!=0;
        if(c){
            copy(c->title,selected.name(),sizeof c->title);
            windowCursor(false);gui_backend_title(&c->win,c->title);
            a.gdi->target(SURFACE_SCREEN);
        }
        a.log("EDITOR TITLE ");a.log(selected.name());a.log("\r\n");
        return Ok;
    }
    case Call::DocGlyph: return arg<=0xffff?a.conio->glyph(uint8_t(arg>>8),uint8_t(arg)):BadArgument;
    case Call::DocField: {
        if(module::settingsClient(ctx.program))return Denied;
        if(c || graphic(ctx))return Denied;
        FieldRequest r;char text[MaxText];
        if(!get(arg,r) || !string(r.text,text,sizeof text))return BadAddress;
        if(r.x<0||r.x>=80||r.y<0||r.y>=25||r.width<1||r.width>80-r.x||r.attr>255)return BadArgument;
        a.conio->field(r.x,r.y,r.width,r.attr,text);return Ok;
    }
    case Call::DocRefreshTimer:
        if(!files || !c || c->pid!=currentTask())return Denied;
        if(arg>2)return BadArgument;
        if(arg==2 && !uiEnabled(uiProfile()))return Denied;
        return monitorFiles(arg)?Ok:Unavailable;
    case Call::DocInput: {
        if(!c && graphic(ctx))return Denied;
        if(arg && !out<Pointer>(arg))return BadAddress;
        if(c)windowOpened();
        Pointer p{};const auto key=a.event(arg?&p:nullptr);
        if(c){c->pointer=p;c->key=key;c->pending=true;}
        if(arg)put(arg,p);return key;
    }
    case Call::DocOpen: {const auto rc=open(ctx,arg);windowLaunchFailure(rc);return rc;}
    case Call::DocGeometry: {
        if(!c)return Denied;
        if(!out<DocumentGeometry>(arg))return BadAddress;
        if(!c->pending)return GUI_PASS;
        if(c->overlay)return Busy;
#ifdef OS_UI_METRICS
        c->started=hal_clock_now();
#endif
        c->pending=false;auto op=a.gui->input(&c->win,c->key,&c->pointer);
#ifdef OS_UI_METRICS
        if(files && op==GUI_MOVED)c->measure(" move");
        c->resizing=op==GUI_RESIZED;
#endif
        a.gdi->target(SURFACE_SCREEN);put(arg,geometry(*c));return op;
    }
    case Call::DocBegin: case Call::DocPresent: {
        if(!c)return Denied;
        if(!out<DocumentGeometry>(arg))return BadAddress;
        windowCursor(false);
#ifdef OS_UI_METRICS
        if(call==Call::DocBegin && !c->resizing)c->started=hal_clock_now();
        const bool partial=c->overlay;
#endif
        if(call==Call::DocBegin){c->overlay=false;c->drawing=true;c->submitted=false;c->surface.synced=false;clearSurfaceBinding(c->surface,false);a.gui->begin(&c->win);}
        else if(c->overlay){c->overlay=false;if(c->submitted)gui_backend_commit_damage(&c->win,c->damage);else gui_backend_commit_overlay(&c->win);}
        else a.gui->present(&c->win);
#ifdef OS_UI_METRICS
        if(files && call==Call::DocPresent){
            c->measure(c->resizing?" resize":partial?" partial":" paint");
            c->resizing=false;
        }
#endif
        if(call==Call::DocPresent){c->drawing=false;windowOpened();}a.gdi->target(SURFACE_SCREEN);put(arg,geometry(*c));return Ok;
    }
    case Call::DocDraw: return c?draw(a,*c,arg):Denied;
    case Call::DocOverlay:
#ifdef OS_UI_METRICS
        if(c)c->started=hal_clock_now();
#endif
        return c?overlay(*c,arg):Denied;
    case Call::DocClose: if(windowOwner()!=currentTask())detachSettingsEmbed(windowOwner(),currentTask());else detachDocument(currentTask(),a);return Ok;
    case Call::DocCount: return a.gui?a.gui->count():0;
    case Call::DocExecutePath: {
        if(!files || !c || !c->win.managed)return Denied;
        AppPathRequest r{};char text[MaxPath];Path exe,doc;
        if(!get(arg,r) || !string(r.program,text,sizeof text))return BadAddress;
        if(Path::parse(text,exe)!=Error::ok || !file_open::executable(exe.name()))return BadArgument;
        if(r.document) {
            if(!string(r.document,text,sizeof text))return BadAddress;
            if(Path::parse(text,doc)!=Error::ok)return BadArgument;
        }
                const bool transient=s.openAssociated;
        s.openAssociated=false;
        if(file_open::same(exe.text(),associations::Editor) && doc.drive()){
            s.browser.selected=doc;s.viewOnly=false;return startDocumentWindow(module::Id::Editor,false,transient);
        }
        return startExternalWindow(exe,doc,transient);
    }
    case Call::DocLaunch: case Call::DocExecute: {
        if(!files)return Denied;
        const bool execute=call==Call::DocExecute;
        const auto id=execute?module::Id(arg):arg==uint32_t(Action::Edit)?module::Id::Editor:
            arg==uint32_t(Action::Settings)?module::Id::Settings:module::Id{};
        if(execute && module::independentProgram(id))return a.tasks->startBackground(id)?Ok:Unavailable;
        if(c && c->win.managed) {
            const auto rc=startDocumentWindow(id,execute);
            return execute?rc:rc==Ok?uint32_t(Action::Files):uint32_t(Action::Rejected);
        }
        if(execute && id==module::Id::Manager)return Ok;
        const auto child=id==module::Id::Editor?Action::Edit:id==module::Id::Settings?Action::Settings:
            (id==module::Id::Syscall || module::settingsProvider(id))?Action::Launch:Action::Rejected;
        if(child==Action::Rejected)return Denied;
        if(a.gui && a.gui->count()>(execute?1u:0u))return Busy;
        if(execute){s.viewOnly=false;if(child==Action::Edit)s.browser.selected={};if(child==Action::Launch)s.launchModule=id;}
        detachDocument(currentTask(),a);
        const auto reply=a.tasks->launchAndWait(child);
        return execute?(reply==Action::Shutdown?Interrupted:reply==Action::Rejected?Unavailable:Ok):uint32_t(reply);
    }
    case Call::DocStartWindow:
        return files && c && c->win.managed && a.gui->focused(currentTask())?startDocumentWindow(module::Id::Editor):Denied;
    case Call::DocStartSketch:
        return files && c && c->win.managed && a.gui->focused(currentTask()) && a.tasks->startBackground(module::Id::Window)?Ok:Unavailable;
    case Call::DocSearch: {
        if(!files||!c||!c->win.managed)return Denied;
        Path scope;char text[MaxPath];
        if(arg&&(!string(arg,text,sizeof text)||Path::parse(text,scope)!=Error::ok))return BadArgument;
        return startSearchWindow(scope);
    }
    case Call::DocStartMenu:return files&&c&&c->win.managed?startApplicationMenu():Denied;
    default:return Invalid;
    }
}
}
