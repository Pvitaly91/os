#include "apps/desktop.hpp"
#include "apps/taskbar_style.hpp"

// Shared rendering and hit-testing logic, executed by the Ring 3 service
// in the guest and by a native adapter in the host layout tests.
static int render(const Display& d,os::app::Bar& bar,uint32_t time=0) {
    using namespace os::app;
    using namespace desktop;
    Layout l(bar.mode);
    const auto labelText=[&](int x,int y,int width,unsigned ink,const char* s){
        char clipped[32];unsigned n=0;
        while(n+1<sizeof clipped && int(n+1)*GUI_FONT_W<=width && s[n]){clipped[n]=s[n];++n;}
        clipped[n]=0;if(n)d.text(x,y,ink,clipped);
    };
    if (bar.program!=Action::Shell) {
        WindowLayout window(bar.mode);
        const Rect r=window.frame,c=window.close,home=window.home;
        const unsigned ink=color(bar.accent);
        if (bar.clickX>=0)
            return c.contains(bar.clickX,bar.clickY) || home.contains(bar.clickX,bar.clickY) ? 0 : -1;
        d.fill(r.x+4,r.y+4,r.w,r.h,0x091523);
        d.fill(r.x,r.y,r.w,r.h,0x29425b);
        d.fill(r.x,r.y,r.w,21,0x1e334b);
        d.fill(r.x,r.y,r.w,1,ink);
        d.text(r.x+9,r.y+6,0xffffff,programName(bar.program));
        if (l.compact) d.text(r.x+83,r.y+4,0xb9cae4,"F11 X / F12 Y");
        else d.text(r.x+r.w-122,r.y+6,0xb9cae4,"Esc Close");
        d.fill(c.x,c.y,c.w,c.h,0x80434e);
        d.text(c.x+8,c.y+4,0xffffff,"X");
        panelBase(l,bar.accent,d.fill,labelText,time);
        panelTask(l,bar.accent,0,programName(bar.program),true,d.fill,labelText);
        return -1;
    }
    if (bar.clickX>=0)return -1;
    panelBase(l,bar.accent,d.fill,labelText,time);
    return -1;
}
#ifdef OS_USER_PANEL
#include "apps/user_libraries.hpp"
namespace {
using namespace os::user;
PanelResponse response;
UserGdi graphics{};
SurfaceView view{};
uint8_t atlas[SurfaceFontBytes];
bool active,graphicsReady;
int barY;
bool acquire(const PanelRequest& q) {
    active=false;
    if(q.x>=0)return false;
    SurfaceView next{};
    if(surfaceAcquire(SurfacePanel,next)==Ok) {
        view=next;
        if(!graphicsReady)graphicsReady=openGdi(nullptr,graphics) &&
            invoke(Call::SurfaceFont,address(atlas))==Ok && graphics.fontRows(atlas,sizeof atlas);
        const GdiSurface target{reinterpret_cast<uint32_t*>(view.address),view.width,view.height,view.stride,view.bytes/4};
        barY=int(q.height-view.height);
        active=graphicsReady && graphics.surfaceAt(&target,0,barY);
    }
    if(!active && view.token){if(graphicsReady)graphics.surface(nullptr);surfaceRelease(SurfacePanel,view.token);view={};}
    return active;
}
PanelDraw* command(unsigned kind,int x,int y,int w,int h,unsigned rgb) {
    if(response.count>=PanelCommands){response.count=PanelCommands+1;return nullptr;}
    auto& c=response.commands[response.count++];
    c={kind,rgb,x,y,w,h,{}};return &c;
}
void fill(int x,int y,int w,int h,unsigned rgb){if(active && y>=barY)graphics.draw.fill(x,y,w,h,rgb);else command(PanelFill,x,y,w,h,rgb);}
void text(int x,int y,unsigned rgb,const char* s){
    if(active && y>=barY){graphics.draw.text(x,y,rgb,s);return;}
    if(auto* c=command(PanelText,x,y,0,0,rgb)) {
        unsigned n=0;while(n+1<PanelTextBytes && s[n]){c->text[n]=s[n];++n;}
        c->text[n]=0;
    }
}
}
static int renderManaged(const PanelRequest& q) {
    if(!active)return PanelFallback;
    auto& g=graphics.draw;
    using namespace os::app::desktop;
    const Layout l({q.width,q.height,q.format});
    panelBase(l,q.accent,g.fill,g.label,q.clock);
    for(unsigned i=0;i<PanelSlots;++i)if(q.slots&(1u<<i))
        panelTaskIcon(l,q.accent,i,q.entries[i].title,i==q.focus,g.fill,g.label,q.slots,os::module::Id(q.entries[i].program));
    return -1;
}
extern "C" void app_main(unsigned) {
    using namespace os::user;
    using namespace os::app;
    if(invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=(Basic|PanelService|Surfaces) ||
       invoke(Call::PanelReceive,0)!=BadAddress || invoke(Call::PanelReply,0)!=BadAddress ||
       invoke(Call::VideoFill,0)!=Denied || invoke(Call::SystemPanel,0)!=Denied ||
       invoke(Call::FileMask)!=Denied || invoke(Call::LibraryOpen,0)!=Denied ||
       invoke(Call::Allocate,4096)!=Denied || invoke(Call::IpcOpen,0)!=Denied || invoke(Call::SurfaceAcquire,0)!=Denied)exit(1);
    Display d{};d.fill=fill;d.text=text;
    log("TASKBAR USER API READY\r\n");
    bool first=true,verifiedSurface=false;
    for(;;) {
        PanelRequest q{};
        auto rc=invoke(Call::PanelReceive,address(&q));
        if(rc==Interrupted)exit(0);
        if(rc!=Ok)exit(2);
        if(first) {
            response={};response.token=q.token+1;
            if(invoke(Call::PanelReply,address(&response))!=BadArgument)exit(4);
            log("TASKBAR IPC VALIDATION PASS\r\n");first=false;
        }
        response={};response.token=q.token;
        Bar bar{{q.width,q.height,q.format},0,q.accent,q.x,q.y,Action(q.program)};
        if(q.x<0 && !verifiedSurface) {
            SurfaceView forbidden{};
            if(surfaceAcquire(SurfaceDesktop,forbidden)!=Denied)exit(7);
        }
        acquire(q);
        response.result=q.program==PanelManaged?renderManaged(q):render(d,bar,q.clock);
        if(active) {
            // Always publish the entire strip. The broker stages it until
            // PanelReply validates the token and any projected-frame commands.
            if(surfaceSubmit(SurfacePanel,view,{0,0,int(view.width),int(view.height)})!=Ok)exit(5);
            response.surfaceToken=view.token;graphics.surface(nullptr);active=false;
            if(!verifiedSurface) {
                // A staged strip cannot be published by an unrelated response,
                // or released before its validated reply.
                response.surfaceToken=0;
                if(invoke(Call::PanelReply,address(&response))!=BadArgument ||
                   surfaceRelease(SurfacePanel,view.token)!=Busy)exit(6);
                response.surfaceToken=view.token;verifiedSurface=true;
                log("TASKBAR SURFACE VALIDATION PASS\r\n");
            }
        }
        rc=invoke(Call::PanelReply,address(&response));
        if(rc==Interrupted)exit(0);
        if(rc!=Ok)exit(3);
    }
}
#else
extern "C" int panel_main(const os::app::Services* api,os::app::Bar& bar) {
    return os::app::accepts(api)?render(*api->display,bar):-1;
}
#endif
