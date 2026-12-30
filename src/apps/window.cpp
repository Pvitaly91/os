#include "apps/user_libraries.hpp"

// Ring 3 drawing pad. Only the tightly packed client pixels cross the ABI.
namespace {
using namespace os::user;
const uint32_t colors[]={0x156fb0,0x03987b,0xf09b35,0xb64060,0x303c56};
struct Pad {
    WindowInfo size{};
    SurfaceView view{};
    UserGdi graphics{};
    UserGui widgets{};
    uint32_t ink=0;
    uint32_t* pixels() {return reinterpret_cast<uint32_t*>(view.address);}
    void box(int x,int y,int w,int h,uint32_t rgb) {graphics.draw.fill(x,y,w,h,rgb);}
    void palette() {
        box(0,0,size.width,38,0xe3ebf1);
        for(unsigned i=0;i<5;++i) {
            if(i==ink)box(9+i*34,5,28,28,0xffffff);
            box(12+i*34,8,22,22,colors[i]);
        }
        widgets.ui.button({int(size.width)-32,9,20,20},"X",1);
    }
    bool resize(WindowInfo next) {
        SurfaceView v{};
        if(surfaceAcquire(next.handle,v)!=Ok || v.width!=next.width || v.height!=next.height)return false;
        const auto previous=size;
        const GdiSurface target{reinterpret_cast<uint32_t*>(v.address),v.width,v.height,v.stride,v.bytes/4};
        if(!graphics.surface(&target))return false;
        size=next;view=v;
        if(!previous.width)box(0,0,size.width,size.height,0xffffff);
        else {
            if(size.width>previous.width)box(previous.width,0,size.width-previous.width,size.height,0xffffff);
            if(size.height>previous.height)box(0,previous.height,size.width,size.height-previous.height,0xffffff);
        }
        palette();return true;
    }
    bool draw(bool full=false) {
        GdiRect damage{};
        const bool changed=graphics.damage(&damage)!=0;
        if(full)damage={0,0,int(size.width),int(size.height)};
        else if(!changed)return true;
        const auto rc=surfaceSubmit(size.handle,view,damage);
        return rc==Ok || (!full && rc==BadArgument);
    }
};
void fail() {log("R3 WINDOW ERROR\r\n");os::user::exit(2);}
}
extern "C" void app_main(unsigned) {
    using namespace os::user;
    Pad pad{};
    if(!openGdi(nullptr,pad.graphics))fail();
    log("GDI USER READY\r\n");
    if(!openGui(pad.graphics.draw,nullptr,pad.widgets))fail();
    log("GUI USER READY\r\n");
    WindowInfo info{};
    if(invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=(Basic|Windows|Shared|Surfaces) ||
       invoke(Call::VideoFill)!=Denied || invoke(Call::InputEvent)!=Denied ||
       invoke(Call::WindowCreate,1)!=BadAddress || windowCreate("bad",0,200,info)!=BadArgument)fail();
    if(windowCreate("Sketch   /   Ring 3",380,230,info)!=Ok) {
        log("R3 WINDOW UNAVAILABLE\r\n");os::user::exit(3);
    }
    WindowInfo invalid=info;
    invalid.handle^=0x80000000u;
    if(windowClose(invalid.handle)!=Denied || windowInfo(invalid.handle,invalid)!=Denied ||
       windowPresent(invalid,0)!=Denied || windowCreate("again",300,200,invalid)!=Busy ||
       !pad.resize(info)) fail();
    if(info.handle>1 && windowClose(info.handle-1)!=Denied)fail();
    const auto tiny=sharedCreate(4);
    SharedView small{};
    if(tiny>=0x80000000u || sharedMap(tiny,SharedReadWrite,small)!=Ok ||
       windowPresent(info,tiny)!=BadArgument || sharedClose(tiny)!=Ok ||
       windowPresent(info,tiny)!=NoPeer)fail();
    invalid=info; ++invalid.width;
    if(windowPresent(invalid,pad.view.token)!=BadArgument || windowPresent(info,0)!=NoPeer ||
       windowPresent(info,pad.view.token)!=Denied ||
       sharedClose(pad.view.token)!=Denied || sharedMap(pad.view.token,SharedReadWrite,small)!=Denied ||
       sharedGrant(pad.view.token,current()+1,SharedRead)!=Denied ||
       surfaceSubmit(info.handle,pad.view,{0,0,1,1})!=BadArgument ||
       surfaceSubmit(info.handle,pad.view,{int(info.width),0,1,1})!=BadArgument ||
       surfaceSubmit(info.handle^0x80000000u,pad.view,{0,0,1,1})!=Denied || !pad.draw(true))fail();
    log("R3 WINDOW READY\r\n");
    bool diagnostic=false;
    for(;;) {
        WindowEvent e{};
        if(windowEvent(info.handle,e)!=Ok)fail();
        if(e.kind==WinClose)break;
        if((e.kind==WinResize || e.kind==WinInputReset)) {
            if(windowInfo(info.handle,info)!=Ok || !pad.resize(info) || !pad.draw(true))fail();
            log("R3 WINDOW RESIZED\r\n");
        } else if(e.kind==WinPointer && (e.buttons&1)) {
            if(e.y>=38)pad.box(e.x-3,e.y-3,7,7,colors[pad.ink]);
            else if(e.pressed&1) {
                if(e.x>=9 && e.x<179)pad.ink=(e.x-9)/34;
                if(pad.widgets.hit({int(pad.size.width)-34,0,34,38},e.x,e.y))pad.box(0,38,pad.size.width,pad.size.height-38,0xffffff);
                pad.palette();
            }
            if(!pad.draw())fail();
            if(e.pressed&1)log("R3 WINDOW CLICK\r\n");
        } else if(e.kind==WinKey) {
            if(e.key==K_F3) {diagnostic=true;continue;}
            if(diagnostic && e.key==K_F4) { // Diagnostic: exercise exit cleanup with the surface still mapped.
                log("R3 WINDOW FAULT TEST\r\n");
                __asm { ud2 }
            }
            diagnostic=false;
            if(e.key=='b') {
                log("R3 WINDOW BUSY\r\n");
                const auto start=ticks();
                do {
                    __asm {
                        mov ecx,100000
                    work:
                        dec ecx
                        jnz work
                    }
                } while(ticks()-start<80);
                log("R3 WINDOW RESUMED\r\n");
                continue;
            }
            if(e.key==' ')pad.ink=(pad.ink+1)%5;
            if(e.key=='c')pad.box(0,38,pad.size.width,pad.size.height-38,0xffffff);
            pad.palette();if(!pad.draw())fail();
            log("R3 WINDOW KEY\r\n");
        }
    }
    pad.graphics.surface(nullptr);
    if(windowClose(info.handle)!=Ok || windowClose(info.handle)!=Denied || surfaceRelease(info.handle,pad.view.token)!=Denied || sharedClose(pad.view.token)!=NoPeer)fail();
    log("R3 WINDOW CLOSED\r\n");
    os::user::exit();
}
