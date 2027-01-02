#include "core/gui_api.h"
#include "core/user_gdi.h"
#include "apps/ui_transition.hpp"
#include "core/user_gui.hpp"
#include "fs/files.hpp"
#include <cstring>
#include "core/display_protocol.hpp"
#include "core/wm_protocol.hpp"
#include "graphics/raster.h"
#include "x86/ps2_mouse.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define REQUIRE(x) do { if (!(x)) { std::fprintf(stderr,"graphics.cpp:%d %s\n",__LINE__,#x); std::exit(1); } } while (0)
namespace {
unsigned draws,blits,backgroundPixels,shape;
bool captureText;
std::vector<std::string> drawnText;
std::vector<int> queued;
size_t at;
int auxiliary() {return at<queued.size()?queued[at++]:-1;}
void packets() {
    Ps2Mouse m{};
    Pointer p{};
    // Press, three motion packets (including negative Y), release at +1.
    queued={9,5,2, 9,7,0, 9,3,1, 8,1,0};
    at=0;
    auto next=[&] {
        while (at<queued.size()) if (ps2_event(&m,uint8_t(auxiliary()),&p,auxiliary)) return true;
        return false;
    };
    REQUIRE(!ps2_event(&m,9,&p,auxiliary) && !ps2_event(&m,0,&p,auxiliary));
    REQUIRE(ps2_event(&m,0,&p,auxiliary) && p.buttons==1 && !at);
    REQUIRE(next() && p.buttons==1 && p.dx==15 && p.dy==-3);
    REQUIRE(next() && p.buttons==0 && p.dx==1 && p.dy==0 && !next());
    // The first byte of a new movement can arrive alone.
    queued={9,0,0, 9,1,0, 25}; at=0;
    REQUIRE(next() && next() && p.dx==1 && m.used==1);
    queued={254,0}; at=0;
    REQUIRE(next() && p.dx==-2 && !m.used);
    Ps2Mouse wheel{};wheel.wheelMode=3;
    REQUIRE(!ps2_byte(&wheel,8,&p)&&!ps2_byte(&wheel,0,&p)&&!ps2_byte(&wheel,0,&p));
    REQUIRE(ps2_byte(&wheel,255,&p)&&wheel.wheelPending==-1);
    wheel.wheelPending=0;wheel.wheelMode=4;
    REQUIRE(!ps2_byte(&wheel,8,&p)&&!ps2_byte(&wheel,0,&p)&&!ps2_byte(&wheel,0,&p));
    REQUIRE(ps2_byte(&wheel,0x1f,&p)&&wheel.wheelPending==-1);
}
bool same(GdiRect a,GdiRect b) {return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h;}
}
namespace {
unsigned plans=0;
unsigned policies[4]{};
bool hostPolicy(const os::user::WmRequest& snapshot,os::user::WmResponse& r) {
    using namespace os::user;
    auto q=snapshot;q.token=++policies[q.kind];
    REQUIRE(os::wm::plan(q,r) && os::wm::valid(q,r));
    return true;
}
void windowPolicies() {
    using namespace os::user;using namespace os::wm;
    WmRequest q{};q.token=1;q.kind=WmPlace;q.width=800;q.height=600;q.barY=568;q.minW=220;q.minH=210;
    WmResponse r{};REQUIRE(plan(q,r) && valid(q,r) && os::wm::same(r.state.frame,{60,54,680,460}));
    // Explicit placement must be respected even with other windows open.
    auto popup=q;popup.count=2;popup.state.normal={32,400,280,210};
    WmResponse menu{};REQUIRE(plan(popup,menu) && valid(popup,menu) && os::wm::same(menu.state.frame,{32,358,280,210}));
    q.state=r.state;q.kind=WmGeometry;q.managed=1;q.slot=0;q.key=K_POINTER;q.x=100;q.y=65;q.buttons=q.pressed=1;
    REQUIRE(plan(q,r) && valid(q,r) && r.state.capture==Move);
    q.state=r.state;q.pressed=0;
    for(int i=0;i<512;++i){q.x=(i*13)%800;q.y=(i*19)%600;q.buttons=1;REQUIRE(plan(q,r) && valid(q,r));
        REQUIRE(r.state.frame.w==680 && r.state.frame.h==460 && r.state.frame.x==clamp(q.x-40,VisibleTitle-680,800-VisibleTitle) && r.state.frame.y==clamp(q.y-11,-AboveTop,568-VisibleHeight));
        auto bad=r;bad.state.frame.x=bad.state.normal.x=-680;REQUIRE(!valid(q,bad));bad=r;bad.state.frame.w=0x7fffffff;REQUIRE(!valid(q,bad));
        bad=r;bad.state.capture=63;REQUIRE(!valid(q,bad));bad=r;bad.token++;REQUIRE(!valid(q,bad));q.state=r.state;}
    q.x=100;q.y=65;q.buttons=0;REQUIRE(plan(q,r) && valid(q,r) && !r.state.capture && os::wm::same(r.state.frame,{60,54,680,460}));
    q.state=r.state;q.key=K_F11;REQUIRE(plan(q,r) && valid(q,r) && r.op==GUI_MAXIMIZED);
    q.state=r.state;REQUIRE(plan(q,r) && valid(q,r) && r.op==GUI_RESTORED);
    q.kind=WmRoute;q.count=2;q.slot=1;q.key=K_POINTER;q.buttons=q.pressed=1;q.x=20;q.y=20;
    q.rows[0]={0,0,{0,0,300,300}};q.rows[1]={1,0,{100,100,300,300}};
    REQUIRE(plan(q,r) && valid(q,r) && r.activate==0 && r.forward && !r.deliver);
    q.buttons=q.pressed=2;
    REQUIRE(plan(q,r) && valid(q,r) && r.activate==0 && r.forward && !r.deliver);
    auto noForward=r;noForward.forward=0;REQUIRE(!valid(q,noForward));
    q.buttons=q.pressed=1;
    auto bad=r;bad.activate=3;REQUIRE(!valid(q,bad));bad=r;bad.minimize=8;REQUIRE(!valid(q,bad));
    q.x=150;q.y=150;REQUIRE(plan(q,r) && valid(q,r) && r.deliver && !r.forward);
    q.x=8;q.y=580;REQUIRE(plan(q,r) && valid(q,r) && r.minimize==3);
    q.rows[0].flags=WmMinimized;q.key=K_F12;REQUIRE(plan(q,r) && valid(q,r) && r.activate==0);
    q.rows[1].flags=WmCaptured;REQUIRE(plan(q,r) && valid(q,r) && r.activate==WmNone);
    q.count=8;q.slot=15;q.key=K_POINTER;q.y=580;
    unsigned mask=0;
    for(unsigned i=0;i<8;++i){unsigned slot=1+2*i;mask|=1u<<slot;q.rows[i]={slot,0,{10,10,300,300}};}
    const os::app::desktop::Layout l({800,600,PIXEL_XRGB8888});
    for(unsigned i=0;i<8;++i){auto b=l.taskButtonFor(mask,1+2*i);q.x=b.x+b.w/2;
        REQUIRE(b.w>0 && plan(q,r) && valid(q,r) && r.activate==1+2*i);}
    REQUIRE(l.taskButtonFor(1,0).w>l.taskButtonFor(mask,1).w);
}
bool hostCompose(const os::user::DisplayRequest& snapshot,os::user::DisplayResponse& r) {
    auto q=snapshot;q.token=++plans;
    return os::display_server::plan(q,r) && os::display_server::valid(q,r);
}
void displayPlans() {
    using namespace os::user;
    using namespace os::display_server;
    uint32_t seed=1337;
    auto random=[&](unsigned n){seed=seed*1664525u+1013904223u;return int((seed>>8)%n);};
    for(unsigned run=0;run<512;++run) {
        DisplayRequest q{};q.token=run+1;q.width=32;q.height=24;q.count=run%5;
        auto rect=[&](){int x=random(32),y=random(24);return DisplayRect{x,y,1+random(32-x),1+random(24-y)};};
        q.dirty=rect();
        for(unsigned i=0;i<q.count;++i) {
            auto f=rect();if(run&1){f.x-=f.w/2;f.y-=f.h/2;}else if(run&2){f.x+=f.w/2;f.y+=f.h/2;if(f.x>=32)f.x=31;if(f.y>=24)f.y=23;}
            q.layers[i]={SURFACE_WINDOW+i,f,{random(32)-f.w/2,random(24)-f.h/2,f.w,f.h}};
        }
        DisplayResponse r{};
        REQUIRE(plan(q,r) && valid(q,r));
        // Independent pixel oracle checks both visibility and source offsets.
        for(int y=q.dirty.y;y<q.dirty.y+q.dirty.h;++y)for(int x=q.dirty.x;x<q.dirty.x+q.dirty.w;++x) {
            unsigned plane=SURFACE_BACKGROUND;int sx=x,sy=y;
            for(unsigned i=0;i<q.count;++i) {
                const auto& l=q.layers[i];const auto f=l.frame;
                if(x>=f.x && x<f.x+f.w && y>=f.y && y<f.y+f.h) {
                    plane=l.plane;sx=l.source.x+x-f.x;sy=l.source.y+y-f.y;
                }
            }
            unsigned found=0;
            for(unsigned i=0;i<r.count;++i) {
                const auto& c=r.commands[i];
                if(x>=c.x && x<c.x+c.w && y>=c.y && y<c.y+c.h) {
                    REQUIRE(c.plane==plane && c.sx+x-c.x==sx && c.sy+y-c.y==sy);++found;
                }
            }
            REQUIRE(found==1);
        }
        auto bad=r;bad.token++;REQUIRE(!valid(q,bad));
        bad=r;bad.commands[0].plane=SURFACE_SCREEN;REQUIRE(!valid(q,bad));
        bad=r;bad.commands[0].sx++;REQUIRE(!valid(q,bad));
        bad=r;bad.commands[0].x=-1;REQUIRE(!valid(q,bad));
        bad=r;--bad.count;REQUIRE(!valid(q,bad));
        bad=r;bad.count=DisplayBlits+1;REQUIRE(!valid(q,bad));
        if(r.count<DisplayBlits){bad=r;bad.commands[bad.count++]=bad.commands[0];REQUIRE(!valid(q,bad));}
    }
}
}
void fileDialogs(const os::user::UserGui& gui) {
    using namespace os::user;
    using os::Error;
    struct Script { std::vector<int> keys; size_t pos=0; unsigned paints=0; };
    Script script;
    const FileDialogHost host{&script,
        [](void*,GdiRect* rect)->int{*rect={0,0,480,336};return 1;},
        [](void* ctx)->int{++static_cast<Script*>(ctx)->paints;return 1;},
        [](void* ctx,Pointer*)->int{auto& s=*static_cast<Script*>(ctx);return s.pos<s.keys.size()?s.keys[s.pos++]:FileDialogWindowError;},
        []()->uint32_t{return (1u<<2)|(1u<<3);},
        [](const char* path,uint32_t first,FileInfo* rows,uint32_t capacity,ListResult* out)->uint32_t{
            const char* names[]={"Folder","plain.txt","Image.PNG","Data.cfg"};
            if(std::strcmp(path,"C:\\") && std::strcmp(path,"D:\\")){*out={0,Invalid};return Ok;}
            unsigned n=0;for(unsigned i=first;i<4 && n<capacity;++i){
                rows[n]={};std::strcpy(rows[n].name,names[i]);rows[n++].flags=i==0?Directory:0;
            }
            *out={n,first+n<4?first+n:Invalid};return Ok;
        },
        [](const char* path,FileInfo* out)->uint32_t{
            const char* names[]={"C:\\Folder","C:\\plain.txt","C:\\Image.PNG","C:\\Data.cfg","D:\\Folder","D:\\Image.PNG"};
            for(unsigned i=0;i<6;++i)if(!std::strcmp(path,names[i])){*out={};out->flags=(i==0 || i==4)?Directory:0;return Ok;}
            return uint32_t(Error::notFound);
        },[]()->uint32_t{return 10;}};
    FileDialogResult result{};
    auto run=[&](FileDialogMode mode,const char* name,std::vector<int> keys,const char* filter=nullptr,const char* ext=nullptr){
        script={keys};FileDialogRequest q{mode,"C:\\",name,filter,ext};
        return gui.fileDialog(&host,&q,&result);
    };
    REQUIRE(run(FileSave,"New.ini",{K_ENTER})==FileDialogAccept && std::string(result.path)=="C:\\New.ini" && !result.replace);
    REQUIRE(run(FileSave,"README",{K_ENTER})==FileDialogAccept && std::string(result.path)=="C:\\README");
    REQUIRE(run(FileSave,"plain.txt",{K_ENTER,K_ESC})==FileDialogCancel && !result.path[0] && !result.replace);
    REQUIRE(run(FileSave,"plain.txt",{K_ENTER,K_ENTER})==FileDialogAccept && result.replace && script.paints>=2);
    REQUIRE(run(FileSave,"Missing\\file.cfg",{K_ENTER,K_ESC})==FileDialogCancel && !result.path[0]);
    REQUIRE(run(FileOpen,"Data.cfg",{K_ENTER})==FileDialogAccept && std::string(result.path)=="C:\\Data.cfg");
    REQUIRE(run(FileOpen,"plain.txt",{K_ENTER,K_ESC},"Images","png;jpg")==FileDialogCancel);
    REQUIRE(run(FileOpen,nullptr,{K_DOWN,K_DOWN,K_ENTER},"Images","png;jpg")==FileDialogAccept && std::string(result.path)=="C:\\Image.PNG");
    REQUIRE(run(FileOpen,"plain.txt",{K_F6,K_ENTER},"Images","png;jpg")==FileDialogAccept);
    REQUIRE(run(FileOpen,"D:\\Image.PNG",{K_ENTER},"Images","png;jpg")==FileDialogAccept && std::string(result.path)=="D:\\Image.PNG");
    REQUIRE(run(FileOpen,nullptr,{K_DOWN,K_ENTER,K_ESC})==FileDialogCancel);
}
static void effectsTest(){
    using namespace os::user;
    static uint8_t coverage[44*44];
    static std::vector<unsigned> codes;
    std::fill_n(coverage,sizeof coverage,128);
    UiFx fx{OS_UIFX_ABI,sizeof(UiFx),
        [](unsigned c)->const uint8_t*{codes.push_back(c);return coverage;},
        [](unsigned,unsigned)->const uint8_t*{return coverage;},
        [](unsigned x,unsigned y){return x+y<3?128u:255u;},
        [](unsigned e,unsigned d){return d?255*e/d:255u;}};
    GdiDecor decor{};
    GdiHostFx host{{OS_GDI_FX_HOST,sizeof(GdiHostFx),nullptr,nullptr},&fx,&decor};
    UserGdi g{OS_USER_GDI_ABI,sizeof(UserGdi)};
    ++fx.abi;REQUIRE(!gdi_main(&host.base,&g));--fx.abi;
    --fx.bytes;REQUIRE(!gdi_main(&host.base,&g));++fx.bytes;
    const auto glyph=fx.glyph;fx.glyph=nullptr;REQUIRE(!gdi_main(&host.base,&g));fx.glyph=glyph;
    REQUIRE(gdi_main(&host.base,&g) && user_gdi_valid(&g) && gdi_decor_valid(&decor));
    FileIconDraw icon=nullptr;
    GuiClientHostFx h{{GuiFxHost,sizeof(GuiClientHostFx)},&decor,&icon};
    UserGui gui{OS_USER_GUI_ABI,sizeof(UserGui)};
    REQUIRE(gui_main(&g.draw,&h.base,&gui) && userGuiValid(gui) && icon);
    GuiWindow dialogWindow{};dialogWindow.frame={-380,-8,480,336};
    TuiDialog prompt{"Confirm","Save?",nullptr,"Save",nullptr,0,1};
    REQUIRE(gui.dialogStep(&dialogWindow,&prompt,K_ENTER,nullptr)==TUI_CANCEL);
    dialogWindow.managed=1;
    REQUIRE(gui.dialogStep(&dialogWindow,&prompt,K_ENTER,nullptr)==TUI_ACCEPT);
    --dialogWindow.frame.x;
    REQUIRE(gui.dialogStep(&dialogWindow,&prompt,K_ENTER,nullptr)==TUI_CANCEL);
    constexpr unsigned guard=0xdeadbeef;
    uint32_t memory[18*15+2];
    std::fill_n(memory,18*15+2,guard);
    GdiSurface target{memory+1,16,15,18,18*15};
    REQUIRE(g.surfaceAt(&target,-11,-12));
    g.draw.fill(-11,-12,16,15,0);
    REQUIRE(g.clip({-9,-10,11,10}));
    const uint8_t a[]={0,255,128,0,0,255,0,64};
    REQUIRE(!decor.mask({-9,-10,3,2},a,5,7,0xffffff));
    REQUIRE(!decor.mask({-9,-10,3,2},a,2,sizeof a,0xffffff));
    REQUIRE(!decor.mask({-9,-10,3,2},a,UINT32_MAX,sizeof a,0xffffff));
    REQUIRE(decor.mask({-9,-10,3,2},a,5,sizeof a,0xffffff));
    auto pixel=[&](unsigned x,unsigned y){return memory[1+y*18+x];};
    REQUIRE(pixel(2,2)==0 && pixel(3,2)==0xffffff && pixel(4,2)==0x808080);
    REQUIRE(pixel(2,3)==0xffffff && pixel(3,3)==0 && pixel(4,3)==0x404040);
    g.draw.fill(-11,-12,16,15,0);
    g.draw.label(-14,-16,180,0xffffff,"\xd2\x90\xd1\x94\xd0\x86\xe2\x80\x99\xd1\x97");
    REQUIRE((codes==std::vector<unsigned>{0xf0,0xf3,0xf4,0xfa,0xf7}));
    REQUIRE(pixel(2,2)==0x808080);
    codes.clear();
    g.draw.label(-14,-16,720,0xffffff,"Привіт.txt Ґанок Єнот Ім’я Їжак ґєії");
    REQUIRE((codes==std::vector<unsigned>{
        0x8f,0xe0,0xa8,0xa2,0xf5,0xe2,'.','t','x','t',' ',
        0xf0,0xa0,0xad,0xae,0xaa,' ',0xf2,0xad,0xae,0xe2,' ',
        0xf4,0xac,0xfa,0xef,' ',0xf6,0xa6,0xa0,0xaa,' ',0xf1,0xf3,0xf5,0xf7}));
    REQUIRE(decor.icon(-13,-16,UIFX_FOLDER,22,0xff0000));
    REQUIRE(!decor.icon(-13,-16,UIFX_FOLDER,15,0xff0000));
    REQUIRE(!decor.rounded(-9,-10,9,10,0x334455));
    auto button=[&](){
        g.draw.fill(-9,-10,11,10,0);
        REQUIRE(decor.rounded(-9,-10,11,10,0xffffff));
        REQUIRE(pixel(2,2)==0x808080 && pixel(7,7)==0xffffff);
    };
    button();button();
    REQUIRE(memory[0]==guard && memory[18*15+1]==guard);
    for(unsigned y=0;y<15;++y)for(unsigned x=0;x<18;++x)
        if(x<2 || x>=13 || y<2 || y>=12)REQUIRE(pixel(x,y)==(x>=16?guard:0));
    REQUIRE(g.surface(nullptr) && !decor.icon(0,0,UIFX_FOLDER,22,0));
    os::app::Transition t;
    t.begin(100,0);REQUIRE(t.sample(100,fx.ease)==255 && !t.active());
    t.begin(100,15);REQUIRE(t.sample(106,fx.ease)==102 && t.active());
    t.begin(108,15);REQUIRE(!t.sample(108,fx.ease));
    REQUIRE(t.sample(9999,fx.ease)==255 && !t.active());
    t.begin(UINT32_MAX-2,15);REQUIRE(t.sample(3,fx.ease)==102);
    t.cancel();REQUIRE(t.sample(3,fx.ease)==255);
    os::app::PointerPulse pulse;
    REQUIRE(pulse.point(1,false,50) && !pulse.point(1,false,51) && pulse.opacity(51,fx.ease)>0);
    REQUIRE(pulse.point(1,true,52) && pulse.opacity(52,fx.ease)==255);
    pulse.timing.finishAt(53);
    REQUIRE(!pulse.opacity(53,fx.ease) && !pulse.timing.active());
    // Reset all process-local pointers and exercise the original host ABI.
    REQUIRE(gdi_main(nullptr,&g) && gui_main(&g.draw,nullptr,&gui));
}
void graphicsTest() {
    effectsTest();
    // Compact windows use actual extents (even slot 31), not framebuffer size.
    {
        static unsigned allocated=0,freed=0,calls=0;
        static bool fail=false;
        const OsMemory memory{
            [](uint32_t bytes)->void*{if(fail)return nullptr;allocated+=bytes;++calls;return std::calloc(1,bytes);},
            [](void* ptr)->int{++freed;std::free(ptr);return 1;},nullptr};
        constexpr unsigned width=800,height=600,plane=width*height;
        std::vector<uint32_t> pixels(plane*2+1,0x12345678);
        Framebuffer f{{width,height,PIXEL_XRGB8888},reinterpret_cast<uint8_t*>(pixels.data()),width*4,plane*8};
        REQUIRE(raster_bind(&f));
        const unsigned id=SURFACE_LAST_WINDOW;
        REQUIRE(raster_prepare_window(id,100,70,240,210,&memory) && allocated==240*210*4 && calls==1);
        REQUIRE(raster_target(id));
        raster_fill(0,0,800,600,0xabcdef);
        uint32_t client[12];for(auto& v:client)v=0xff112233;
        REQUIRE(raster_bind_client(id,110,80,4,3,client));
        REQUIRE(raster_target(SURFACE_SCREEN) && raster_blit(id,100,70,240,210,400,300));
        REQUIRE(pixels[300*width+400]==0xabcdef && pixels[310*width+410]==0x112233 && pixels[299*width+400]==0x12345678);
        REQUIRE(!raster_blit(id,99,70,240,210,0,0));
        REQUIRE(raster_prepare_window(id,140,120,240,210,&memory) && calls==1);
        REQUIRE(raster_blit(id,140,120,240,210,0,0) && pixels[10*width+10]==0x112233);
        REQUIRE(raster_prepare_window(id,-130,480,240,210,&memory) && calls==1);
        REQUIRE(raster_blit(id,0,500,110,68,0,0));
        REQUIRE(raster_target(id));raster_fill(-128,490,6,8,0x998877);raster_text(-129,490,0xffffff,"X");
        REQUIRE(raster_prepare_window(id,140,120,240,210,&memory) && raster_target(SURFACE_SCREEN));
        fail=true;REQUIRE(!raster_prepare_window(id,140,120,300,220,&memory));
        REQUIRE(raster_blit(id,140,120,240,210,0,0) && pixels[10*width+10]==0x112233);
        fail=false;REQUIRE(raster_prepare_window(id,140,120,300,220,&memory) && calls==2 && freed==1);
        raster_drop_window(id);raster_release();
        REQUIRE(freed==2 && pixels.back()==0x12345678);
        // Dedicated VRAM does not compete with the tiny physical RAM pool.
        const OsMemory tiny{memory.allocate,memory.release,[](MemoryStats* st){*st={1916,1000,1000,0,0};}};
        pixels.assign(4*plane+1,0x12345678);f.pixels=reinterpret_cast<uint8_t*>(pixels.data());f.capacity=plane*16;
        REQUIRE(raster_bind(&f));
        REQUIRE(raster_prepare_window(SURFACE_WINDOW,100,70,240,210,&tiny));
        REQUIRE(raster_prepare_window(SURFACE_WINDOW+1,100,70,240,210,&tiny));
        REQUIRE(!raster_prepare_window(SURFACE_WINDOW+2,100,70,240,210,&tiny));
        REQUIRE(raster_target(SURFACE_WINDOW+1) && calls==2);
        raster_fill(100,70,240,210,0x123abc);
        REQUIRE(raster_prepare_window(SURFACE_WINDOW+1,-100,450,240,210,&tiny));
        REQUIRE(raster_target(SURFACE_SCREEN) && raster_blit(SURFACE_WINDOW+1,0,450,140,118,0,0));
        REQUIRE(pixels[0]==0x123abc);
        raster_release();
        f.capacity=plane*8;REQUIRE(raster_bind(&f));
        REQUIRE(!raster_prepare_window(SURFACE_WINDOW,100,70,240,210,&tiny) && calls==2);
        raster_release();
    }
    { uint8_t atlas[GUI_FONT_ATLAS_BYTES];raster_window_font(atlas,nullptr);
      bool solid=false,partial=false,cyrillic=false;for(unsigned y=0;y<GUI_FONT_H;++y)for(unsigned x=0;x<GUI_FONT_W;++x){unsigned a=gui_coverage(atlas,'A',x,y);solid|=a==3;partial|=a==1||a==2;cyrillic|=gui_coverage(atlas,0xf6,x,y)!=0;}
      REQUIRE(solid && partial && cyrillic && gui_blend(0,0xffffff,1)==0x555555 && gui_blend(0,0xffffff,3)==0xffffff); }
    displayPlans();
    windowPolicies();
    packets();
    {
        using namespace os::user;
        UserGdi draw{OS_USER_GDI_ABI,sizeof(UserGdi)};
        REQUIRE(gdi_main(nullptr,&draw));
        std::vector<uint32_t> canvas(480*336+2,0x111111);
        GdiSurface surface{canvas.data()+1,480,336,480,480*336};
        REQUIRE(draw.surface(&surface));
        UserGui client{OS_USER_GUI_ABI,sizeof(UserGui)};
        REQUIRE(gui_main(&draw.draw,nullptr,&client) && userGuiValid(client));
        fileDialogs(client);
        UserGui legacy{};legacy.abi=1;legacy.bytes=uint32_t(offsetof(UserGui,fileDialog));
        REQUIRE(gui_main(&draw.draw,nullptr,&legacy) && legacy.abi==1 && legacy.hit && !legacy.fileDialog);
        GuiWindow w{};w.frame={0,0,480,336};
        char data[8]="ab";TuiEdit edit{data,sizeof(data),2,1};
        TuiDialog prompt{"Name","Enter name",nullptr,"OK",&edit,TUI_INSPECT_PATH,1};
        client.ui.dialog(&w,&prompt);
        REQUIRE(canvas[1+100*480+100]!=0x111111 && canvas.front()==0x111111 && canvas.back()==0x111111);
        REQUIRE(client.hit({0,0,10,10},9,9) && !client.hit({0,0,10,10},10,9));
        REQUIRE(client.dialogStep(&w,&prompt,K_HOME,nullptr)==GuiRedraw && edit.cursor==0);
        REQUIRE(client.dialogStep(&w,&prompt,K_DELETE,nullptr)==GuiRedraw && std::string(data)=="b");
        REQUIRE(client.dialogStep(&w,&prompt,'x',nullptr)==GuiRedraw && std::string(data)=="xb");
        REQUIRE(client.dialogStep(&w,&prompt,'/',nullptr)==GuiNoChange && std::string(data)=="xb");
        REQUIRE(client.dialogStep(&w,&prompt,K_F2,nullptr)==TUI_INSPECT);
        REQUIRE(client.dialogStep(&w,&prompt,K_TAB,nullptr)==GuiRedraw && !prompt.acceptFocused);
        REQUIRE(client.dialogStep(&w,&prompt,K_ENTER,nullptr)==TUI_CANCEL);
        Pointer click{};click.pressed=1;click.x=350;click.y=235;
        REQUIRE(client.dialogStep(&w,&prompt,K_POINTER,&click)==TUI_ACCEPT);
        click.x=420;
        REQUIRE(client.dialogStep(&w,&prompt,K_POINTER,&click)==TUI_CANCEL);
    }
    {
        constexpr unsigned guard=0xdeadbeef;
        uint32_t pixels[82];std::fill_n(pixels,82,guard);
        UserGdi client{OS_USER_GDI_ABI,sizeof(UserGdi)};
        REQUIRE(gdi_main(nullptr,&client) && user_gdi_valid(&client));
        GdiSurface target{pixels+1,8,8,10,80};
        auto bad=target;bad.capacity=79;
        REQUIRE(!client.surface(&bad) && client.surface(&target));
        REQUIRE(!client.clip({0,0,9,8}) && client.clip({1,1,6,6}));
        client.draw.fill(-2,-2,12,12,0x112233);
        client.draw.line(0,0,7,7,0xabcdef);
        for(unsigned y=0;y<8;++y)for(unsigned x=0;x<10;++x) {
            bool in=x>=1 && x<7 && y>=1 && y<7;
            REQUIRE(pixels[1+y*10+x]==(in?(x==y?0xabcdefu:0x112233u):guard));
        }
        REQUIRE(pixels[0]==guard && pixels[81]==guard && client.surface(nullptr));
        client.draw.fill(0,0,8,8,0);REQUIRE(pixels[12]==0xabcdef);
        REQUIRE(!client.draw.target(SURFACE_SCREEN));
        GdiHost host{OS_USER_GDI_ABI,sizeof(GdiHost),
            [](int,int,int,int,unsigned){++draws;},
            [](int,int,unsigned,const char* s){drawnText.emplace_back(s);}};
        REQUIRE(gdi_main(&host,&client) && client.clip({0,0,100,50}) && client.surfaceAt(&target,20,30));
        client.draw.fill(18,29,5,4,0x112233);GdiRect dirty{}; REQUIRE(client.damage(&dirty) && same(dirty,{0,0,3,3}) && !client.damage(&dirty));
        REQUIRE(client.surfaceAt(&target,-4,48) && client.clip({-4,48,int(target.width),int(target.height)}));
        client.draw.fill(-4,48,2,2,0x364758);REQUIRE(client.damage(&dirty) && same(dirty,{0,0,2,2}));
        REQUIRE(client.surface(nullptr) && client.clip({0,0,100,50}));
        drawnText.clear();client.draw.label(0,0,36,0,"їжак");
        REQUIRE(drawnText.size()==1 && drawnText[0].size()==4 &&
                uint8_t(drawnText[0][0])==client.draw.glyph(0xd1,0x97));
        client.draw.caption(0,0,18,0,"abcd");REQUIRE(drawnText.back()=="a>");
        drawnText.clear();
    }
    constexpr unsigned stride=808,height=600,plane=height*stride,guard=0xaabbccddu;
    std::vector<uint32_t> pixels(3*plane+1,guard);
    Framebuffer fb{{800,height,PIXEL_XRGB8888},reinterpret_cast<uint8_t*>(pixels.data()),stride*4,plane*12};
    REQUIRE(raster_bind(&fb));
    // A client region is read directly from its compact backing, while the
    // surrounding window chrome remains in its retained plane. Test clipping,
    // non-zero source/destination offsets, alpha masking, and unbind lifetime.
    REQUIRE(raster_target(SURFACE_WINDOW));
    raster_fill(20,30,12,9,0x123456);
    uint32_t clientPixels[20];for(unsigned i=0;i<20;++i)clientPixels[i]=0xff000000u|i;
    REQUIRE(!raster_bind_client(SURFACE_SCREEN,22,32,5,4,clientPixels));
    REQUIRE(!raster_bind_client(SURFACE_WINDOW,799,32,5,4,clientPixels));
    REQUIRE(raster_bind_client(SURFACE_WINDOW,22,32,5,4,clientPixels));
    REQUIRE(raster_target(SURFACE_SCREEN) && raster_blit(SURFACE_WINDOW,20,30,12,9,100,120));
    for(unsigned y=0;y<9;++y)for(unsigned x=0;x<12;++x)
        REQUIRE(pixels[(120+y)*stride+100+x]==(x>=2 && x<7 && y>=2 && y<6?(y-2)*5+x-2:0x123456u));
    REQUIRE(pixels[2*plane+32*stride+22]==0x123456u); // no intermediate upload
    clientPixels[6]=0xff998877;
    REQUIRE(raster_blit(SURFACE_WINDOW,23,33,1,1,101,121) && pixels[121*stride+101]==0x998877u);
    raster_clear_client(SURFACE_WINDOW,1);clientPixels[6]=0x22;
    REQUIRE(raster_blit(SURFACE_WINDOW,23,33,1,1,101,121) && pixels[121*stride+101]==0x998877u);
    REQUIRE(raster_bind_client(SURFACE_WINDOW,22,32,5,4,clientPixels));
    raster_drop_window(SURFACE_WINDOW);
    REQUIRE(raster_blit(SURFACE_WINDOW,23,33,1,1,101,121) && pixels[121*stride+101]==0x998877u);
    // System screen region: direct source write honors stride and does not
    // change offscreen buffers or touch pixels outside the damage region.
    REQUIRE(!raster_present_client(798,590,3,2,clientPixels,5));
    REQUIRE(!raster_present_client(100,130,3,2,clientPixels,2));
    REQUIRE(raster_present_client(100,130,3,2,clientPixels+1,5));
    for(unsigned y=0;y<2;++y)for(unsigned x=0;x<3;++x)
        REQUIRE(pixels[(130+y)*stride+100+x]==(clientPixels[1+y*5+x]&0xffffffu));
    REQUIRE(pixels[130*stride+99]==guard && pixels[130*stride+103]==guard);
    REQUIRE(pixels[2*plane+130*stride+100]==guard);
    // Restore test fixtures before legacy graphics tests.
    std::fill(pixels.begin(),pixels.end(),guard);
    Display d{};
    d.fill=[](int x,int y,int w,int h,unsigned rgb) {++draws; raster_fill(x,y,w,h,rgb);};
    d.text=[](int x,int y,unsigned rgb,const char* s) {++draws; if(captureText)drawnText.emplace_back(s); raster_text(x,y,rgb,s);};
    d.glyph=[](uint8_t a,uint8_t b)->uint8_t {
        // Distinct synthetic glyph slots for UTF-8 Їжак.
        if(a==0xd0 && b==0x87)return 0x81;
        if(a==0xd0 && b==0xb6)return 0x82;
        if(a==0xd0 && b==0xb0)return 0x83;
        if(a==0xd0 && b==0xba)return 0x84;
        return 0;
    };
    d.target=raster_target;
    d.cursorShape=[](unsigned value) { shape=value; raster_cursor_shape(value); };
    d.blit=[](unsigned layer,int x,int y,int w,int h,int u,int v) {
        ++blits;
        if (layer==SURFACE_BACKGROUND) backgroundPixels+=w*h;
        return raster_blit(layer,x,y,w,h,u,v);
    };
    OsGdi gdi{OS_GDI_ABI,sizeof(OsGdi)};
    OsGui gui{OS_GUI_ABI,sizeof(OsGui)};
    auto event=[](Pointer*)->int{return K_ESC;};
    --gdi.bytes;
    REQUIRE(!gdi_backend_main(&d,&gdi));
    ++gdi.bytes;
    REQUIRE(gdi_backend_main(&d,&gdi) && gdi_valid(&gdi));
    ++gui.abi;
    REQUIRE(!gui_backend_main(&gdi,event,&gui));
    --gui.abi;
    REQUIRE(gui_backend_main(&gdi,event,&gui) && gui_valid(&gui));
    GuiWindow w{};
    GuiPlacement place{};
    auto open=[&] { REQUIRE(gui.open(&w,&place,fb.mode,0,"Files",480,336)); };
    auto paint=[&] {
        gui.begin(&w);
        gdi.paint({w.frame.x+20,w.frame.y+54,55,103},0x123456);
        gui.present(&w);
    };
    auto pointer=[&](int x,int y,unsigned pressed,unsigned buttons) {
        Pointer pt{}; pt.x=x; pt.y=y; pt.pressed=pressed; pt.buttons=buttons;
        return gui.input(&w,K_POINTER,&pt);
    };
    REQUIRE(!gui.open(&w,&place,{320,200,PIXEL_RGB332},0,"Files",480,336));
    open(); paint();
    REQUIRE(w.cached && same(w.frame,{60,54,680,460}));
    REQUIRE(!gdi.target(3) && !gdi.blit(SURFACE_WINDOW,-1,0,1,1,0,0));
    REQUIRE(!gdi.blit(SURFACE_WINDOW,0,0,2,2,799,598));
    const uint32_t upload[]={0xff112233,0x445566,0x778899,0xabcdef};
    REQUIRE(!raster_upload(0,0,2,2,upload));
    REQUIRE(raster_target(SURFACE_WINDOW));
    REQUIRE(!raster_upload(799,0,2,2,upload) && !raster_upload(-1,0,2,2,upload));
    REQUIRE(raster_upload(0,0,2,2,upload));
    REQUIRE(pixels[2*plane]==0x112233 && pixels[2*plane+stride+1]==0xabcdef);
    REQUIRE(raster_target(SURFACE_SCREEN));
    const auto original=w.frame;
    const std::vector<uint32_t> snapshot(pixels.begin(),pixels.begin()+plane);
    draws=blits=backgroundPixels=0;
    REQUIRE(pointer(100,65,1,1)==GUI_HANDLED);
    for (int i=1;i<=50;++i) REQUIRE(pointer(100+i,65+i,0,1)==GUI_MOVED);
    REQUIRE(pixels[130+158*stride]==0x123456);
    REQUIRE(!draws && blits==150 && backgroundPixels==50*(680+460-1));
    REQUIRE(pointer(100,65,0,0)==GUI_MOVED && !w.capture);
    REQUIRE(!draws && same(w.frame,original) && std::equal(snapshot.begin(),snapshot.end(),pixels.begin()));
    // Exercise all edges and corners. Return to the initial bounds on release.
    for (int sx=-1;sx<=1;++sx) for (int sy=-1;sy<=1;++sy) {
        if (!(sx||sy)) continue;
        int x=sx<0?61:sx>0?738:400;
        int y=sy<0?55:sy>0?512:284;
        const unsigned expected=!sx?CURSOR_NS:!sy?CURSOR_EW:sx==sy?CURSOR_NWSE:CURSOR_NESW;
        REQUIRE(pointer(x,y,0,0)==GUI_HANDLED && shape==expected);
        raster_cursor(0,0);
        raster_cursor(799,599);
        raster_cursor(-1,-1);
        REQUIRE(std::equal(snapshot.begin(),snapshot.end(),pixels.begin()));
        REQUIRE(pointer(x,y,1,1)==GUI_HANDLED && w.capture);
        REQUIRE(pointer(x-20*sx,y-18*sy,0,1)==GUI_RESIZED && shape==expected);
        REQUIRE(same(w.frame,{sx<0?80:60,sy<0?72:54,sx?660:680,sy?442:460}));
        paint();
        REQUIRE(pointer(x,y,0,0)==GUI_RESIZED && !w.capture && same(w.frame,original));
        paint();
        REQUIRE(std::equal(snapshot.begin(),snapshot.end(),pixels.begin()));
    }
    REQUIRE(pointer(730,504,1,1)==GUI_HANDLED);
    REQUIRE(pointer(0,0,0,1)==GUI_RESIZED && same(w.frame,{60,54,480,336}));
    REQUIRE(pointer(799,599,0,0)==GUI_RESIZED && same(w.frame,{60,54,740,514}));
    auto resized=w.frame;
    REQUIRE(gui.input(&w,K_F11,nullptr)==GUI_MAXIMIZED && same(w.frame,{0,0,800,568}));
    open(); paint();
    REQUIRE(gui.input(&w,K_F11,nullptr)==GUI_RESTORED && same(w.frame,resized));
    REQUIRE(pointer(780,65,1,1)==GUI_CLOSE);
    for (unsigned y=0;y<height*3;++y)
        for (unsigned x=800;x<stride;++x) REQUIRE(pixels[y*stride+x]==guard);
    REQUIRE(pixels.back()==guard);
    // Without a memory service a short aperture must use the direct path.
    --fb.capacity;
    REQUIRE(raster_bind(&fb) && !raster_target(SURFACE_WINDOW));
    place={}; open(); paint();
    REQUIRE(!w.cached && std::equal(snapshot.begin(),snapshot.end(),pixels.begin()));
    REQUIRE(pointer(100,65,1,1)==GUI_HANDLED && pointer(200,120,0,0)==GUI_MOVED);
    paint();
    REQUIRE(same(w.frame,{120,108,680,460}) && pixels[60+54*stride]==pixels[plane+60+54*stride]);
    static uint32_t requested=0,releases=0;
    const OsMemory memory{
        [](uint32_t bytes){ requested+=bytes; return std::calloc(1,bytes); },
        [](void* ptr){ ++releases; std::free(ptr); return 1; },nullptr
    };
    const OsMemory exhausted{[](uint32_t)->void* {return nullptr;},memory.release,nullptr};
    REQUIRE(!raster_cache(&exhausted) && !raster_target(SURFACE_WINDOW));
    REQUIRE(raster_cache(&memory) && raster_cache(&memory) && requested==plane*4);
    place={}; open(); paint();
    REQUIRE(w.cached && std::equal(snapshot.begin(),snapshot.end(),pixels.begin()));
    fb.capacity=plane*4;
    REQUIRE(raster_bind(&fb) && releases==1);
    os::app::gui_backend_desktop(nullptr,false);
    REQUIRE(raster_cache(&memory) && requested==plane*12);
    place={}; open(); paint();
    REQUIRE(w.cached && std::equal(snapshot.begin(),snapshot.end(),pixels.begin()));
    raster_release();
    REQUIRE(releases==2);
    REQUIRE(!raster_target(SURFACE_SCREEN));
    // Two independent owners render to different aperture planes. The overlap
    // must always show the topmost visible client, including after move/close.
    pixels.assign(6*plane+1,guard);fb.pixels=reinterpret_cast<uint8_t*>(pixels.data());fb.capacity=6*plane*4;
    REQUIRE(raster_bind(&fb) && gui_backend_main(&gdi,event,&gui));
    gui_backend_composer(hostCompose);
    gui_backend_window_manager(hostPolicy);
    // Preserve the completed Shell scene as the compositor's background.
    raster_fill(16,16,40,40,0xffcc69);
    os::app::gui_backend_desktop(nullptr,true);
    plans=0;
    static uint32_t pid=101;
    gui.host([](){return pid;},nullptr);
    place={};GuiWindow a{},b{};GuiPlacement bp{};
    REQUIRE(gui.open(&a,&place,fb.mode,0,"Files",480,336) && a.managed);
    REQUIRE(pixels[20+20*stride]==0xffcc69 && pixels[plane+20+20*stride]==0xffcc69);
    auto solid=[&](GuiWindow& win,unsigned color){gui.begin(&win);gdi.paint(win.frame,color);gui.present(&win);};
    solid(a,0x123456); REQUIRE(gui.reserve());pid=102;
    const char title[]="\xd0\x87\xd0\xb6\xd0\xb0\xd0\xba.txt";
    const char encoded[]="\x81\x82\x83\x84.txt";
    captureText=true; drawnText.clear();
    REQUIRE(gui.open(&b,&bp,fb.mode,0,title,400,240) && b.managed && b.plane!=a.plane);
    solid(b,0x654321); REQUIRE(gui.count()==2 && gui.focused(102) && pixels[200*stride+250]==0x654321);
    // Both taskbar and title bar must receive glyphs, never raw UTF-8 bytes.
    REQUIRE(std::count(drawnText.begin(),drawnText.end(),encoded)==2);
    REQUIRE(std::count(drawnText.begin(),drawnText.end(),title)==0);
    captureText=false;
    Pointer select{};select.x=70;select.y=65;select.buttons=select.pressed=1;
    REQUIRE(!gui.route(102,K_POINTER,&select) && gui.focused(101) && pixels[200*stride+250]==0x123456);
    Pointer routed{}; REQUIRE(gui.pending(101,&routed)==K_POINTER && routed.x==70);
    pid=101; select.x=a.frame.x+a.frame.w-78;select.y=a.frame.y+10;
    REQUIRE(gui.input(&a,K_POINTER,&select)==GUI_HANDLED && gui.focused(102) && pixels[200*stride+250]==0x654321);
    REQUIRE(!gui.route(102,K_F12,nullptr) && gui.focused(101) && pixels[200*stride+250]==0x123456);
    gui.remove(101); REQUIRE(gui.count()==1 && gui.focused(102) && pixels[200*stride+250]==0x654321);
    gui.remove(102); REQUIRE(!gui.count() && pixels[200*stride+250]==pixels[plane+200*stride+250] && plans>=5);
    REQUIRE(policies[os::user::WmPlace]==2 && policies[os::user::WmRoute]>=2 && policies[os::user::WmGeometry]>=1);
    raster_release();
    fb.capacity=plane*4;
    REQUIRE(raster_bind(&fb) && gui_backend_main(&gdi,event,&gui));
    captureText=true; drawnText.clear(); bp={};
    REQUIRE(gui.open(&b,&bp,fb.mode,0,title,400,240) && !b.cached);
    solid(b,0x654321);
    REQUIRE(std::count(drawnText.begin(),drawnText.end(),encoded)==2);
    captureText=false; raster_release();
}
