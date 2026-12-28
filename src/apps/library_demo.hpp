#pragma once
#include "apps/user_libraries.hpp"
namespace os::library_demo {
using namespace user;
constexpr uint32_t Magic=0x4c494232;
struct Args {uint32_t magic,fault;};
struct Client {
    OsConio conio{};
    OsTui tui{};
    LibraryView console{},widgets{},graphics{},windowWidgets{};
    UserGdi gdi{};
    UserGui gui{};
    uint32_t pixels[66]{};
    unsigned inset=1;
    // Test only: never call the real display or input driver.
    static unsigned hits;
    static void field(int,int,int,unsigned,const char*){++hits;}
    static uint8_t glyph(uint8_t,uint8_t){return 0;}
    static int event(Pointer*){return K_ESC;}
    bool open() {
        const ConioHost host{OS_CONIO_ABI,sizeof(ConioHost),field,glyph,event};
        const GdiSurface surface{pixels+1,8,8,8,64};
        return openConio(host,conio) && openTui(conio,tui) && openGdi(nullptr,gdi) && gdi.surface(&surface) &&
            gdi.clip({1,1,6,6}) && libraryInfo(module::Id::Gdi,graphics)==Ok && validLibrary(graphics,module::Id::Gdi) &&
            graphics.privateBytes && openGui(gdi.draw,nullptr,gui) &&
            libraryInfo(module::Id::Gui,windowWidgets)==Ok && validLibrary(windowWidgets,module::Id::Gui) && windowWidgets.privateBytes &&
            libraryInfo(module::Id::Conio,console)==Ok && libraryInfo(module::Id::Tui,widgets)==Ok &&
            validLibrary(console,module::Id::Conio) && validLibrary(widgets,module::Id::Tui) &&
            console.privateBytes && widgets.privateBytes && console.base!=widgets.base &&
            conio.wherex()==1 && conio.wherey()==1;
    }
    bool draw() {
        const auto before=hits;
        tui.label(0,0,8,7,"test");
        for(auto& p:pixels)p=0x111111;
        gui.ui.button({-1,-1,10,12},"",1);
        if(pixels[1+inset*8+inset]!=0xdfe9f2 || pixels[0]!=0x111111 || pixels[65]!=0x111111)return false;
        for(auto& p:pixels)p=0x111111;
        gdi.draw.fill(-2,-2,12,12,0x123456);
        gdi.draw.line(0,0,7,7,0xabcdef);
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x) {
            const bool inside=x>=inset && y>=inset && x<8-inset && y<8-inset;
            const uint32_t expected=inside?(x==y?0xabcdef:0x123456):0x111111;
            if(pixels[1+y*8+x]!=expected)return false;
        }
        return hits>before && pixels[0]==0x111111 && pixels[65]==0x111111 &&
            !gdi.draw.target(SURFACE_SCREEN) && gdi.draw.glyph(0xd0,0x87)!=0;
    }
};
inline unsigned Client::hits;
inline void probe(const Args& args) {
    LibraryView unused{};
    Client client;
    if(args.fault>3 || libraryInfo(module::Id::Conio,unused)!=NoPeer ||
       libraryInfo(module::Id::Tui,unused)!=NoPeer || !client.open() ||
       client.console.users<2 || client.widgets.users<2 || client.graphics.users<2 || client.windowWidgets.users<2 || !client.draw()) {
        log("LIB PROBE ERROR\r\n");exit(2);
    }
    client.conio.gotoxy(20,8);
    client.inset=2;
    if(!client.gdi.clip({2,2,4,4}))exit(3);
    if(client.conio.wherex()!=20 || client.conio.wherey()!=8 || !client.draw()) {
        log("LIB PROBE ERROR\r\n");exit(3);
    }
    if(args.fault) {
        log(args.fault==3?"GUI PROBE READONLY\r\n":args.fault==2?"GDI PROBE READONLY\r\n":"LIB PROBE READONLY\r\n");
        auto* p=reinterpret_cast<volatile uint8_t*>((args.fault==3?client.windowWidgets.entry:args.fault==2?client.graphics.entry:client.console.entry));
        *p=*p; // a real Ring 3 write to the shared, read-only code page
        log("LIB PROBE ERROR\r\n");exit(4);
    }
    log("LIB PROBE PRIVATE PASS\r\n");exit(0);
}
}
