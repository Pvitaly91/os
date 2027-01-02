#include "x86/modules.hpp"
#include "core/session.hpp"
#include "core/program.hpp"
#include "apps/text.hpp"
#include "apps/desktop.hpp"
#include "apps/display_modes.hpp"
#include "core/settings_config.hpp"
#include "core/provider_config.hpp"
#include "apps/settings_catalog.hpp"
#include "core/associations.hpp"
#include "apps/file_icons.hpp"
#include "apps/settings_units.hpp"
#include "apps/desktop_items.hpp"
#include "apps/double_click.hpp"
#include "apps/task_table_layout.hpp"
#include "apps/task_monitor.hpp"
#include "apps/taskbar_style.hpp"
#include "core/panel_protocol.hpp"
#include "graphics/raster.h"
#include "graphics/console.h"
#include "fs/fat.hpp"
#include "host/image.hpp"
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace os;
using namespace os::app;
using module::Id;
#define REQUIRE(x) do { if (!(x)) { std::fprintf(stderr,"modules.cpp:%d %s\n",__LINE__,#x); std::exit(1); } } while (0)

extern "C" Action desktop_main(const Services*,Session&);
extern "C" Action manager_main(const Services*,Session&);
extern "C" Action editor_main(const Services*,Session&);
extern "C" Action settings_main(const Services*,Session&);
extern "C" Action shell_main(const Services*,Session&);
extern "C" int panel_main(const Services*,Bar&);

void moduleTests() {
    namespace m=os::module;
    {
        using namespace associations;
        associations::Catalog c;Path p;
        REQUIRE(c.parse(Defaults) && c.count==33);
        REQUIRE(c.lookup(Defaults,"a.JpG",p) && file_open::same(p.text(),"D:\\Apps\\Photo.app"));
        REQUIRE(c.lookup(Defaults,"readme",p) && file_open::same(p.text(),Editor));
        REQUIRE(!c.lookup(Defaults,"test.app",p) && !c.lookup(Defaults,"test.bin",p));
        char edited[user::AssociationCapacity]{};
        REQUIRE(change(Defaults,c.count,".XYZ","C:\\Photo.app",false,edited));
        REQUIRE(c.parse(edited) && c.lookup(edited,"file.xyz",p) && file_open::same(p.text(),"C:\\Photo.app"));
        REQUIRE(!change(Defaults,1,".TXT",Editor,false,edited));
        REQUIRE(!change(Defaults,0,".APP",Editor,false,edited));
        REQUIRE(!change(Defaults,0,".TXT","C:\\OS\\System\\display.app",false,edited));
        REQUIRE(change(Defaults,0,"","",true,edited) && c.parse(edited) && !c.lookup(edited,"a.txt",p));
        REQUIRE(!c.parse("Version=1\n.TXT=C:\\OS\\Apps\\editor.app"));
    }
    {
        const VideoMode modes[]={{800,600,1},{1600,900,1}};
        Display d{};d.modes=modes;d.count=2;
        Preferences p{0,1,0,0};unsigned refresh=1000;bool fallback=false;
        auto read=[&](config::Part part,const char* data){return config::decodePart(part,data,unsigned(strlen(data)),d,p,refresh,fallback);};
        REQUIRE(read(config::DisplayPart,"Version=1\nWidth=1600\nHeight=900\nFormat=1\n") && p.videoMode==1 && !fallback);
        REQUIRE(read(config::MousePart,"Version=1\nMouseSpeed=2\n") && p.pointerSpeed==2 && p.videoMode==1);
        REQUIRE(!read(config::MousePart,"Version=1\nMouseSpeed=9\n") && p.pointerSpeed==2);
        REQUIRE(read(config::OtherPart,"Version=1\nAccent=2\nStartGraphics=1\n") && p.accent==2 && p.startupGraphics==1 && p.pointerSpeed==2);
        REQUIRE(!p.theme && !p.startupTheme);
        p.theme=1;
        char other[128];auto bytes=config::encodePart(config::OtherPart,p,d,other);
        REQUIRE(config::decodePart(config::OtherPart,other,bytes,d,p,refresh,fallback) && !p.theme && !p.startupTheme);
        p.startupTheme=1;
        bytes=config::encodePart(config::OtherPart,p,d,other);
        REQUIRE(config::decodePart(config::OtherPart,other,bytes,d,p,refresh,fallback) && p.theme==1 && p.startupTheme==1);
        REQUIRE(!read(config::OtherPart,"Version=1\nAccent=0\nStartGraphics=0\nStartupTheme=2\n") && p.accent==2 && p.theme==1);
        REQUIRE(!read(config::OtherPart,"Version=1\nAccent=0\nStartGraphics=0\nStartupTheme=") && p.startupTheme==1);
        REQUIRE(read(config::OtherPart,"Version=1\r\nAccent=1\r\nStartGraphics=0\r\n") && !p.theme && !p.startupTheme);
        char legacy[config::Capacity];p.startupTheme=1;
        bytes=config::encode(p,d,legacy);
        REQUIRE(config::decode(legacy,bytes,d,p,fallback) && p.theme==1 && p.startupTheme==1);
        // The optional setting is stored outside Preferences. Client-facing
        // word offsets and the old Settings/System wire ABI remain unchanged.
        static_assert(sizeof(Preferences)==24 && offsetof(Preferences,theme)==16 &&
                      offsetof(Preferences,startupTheme)==20,"legacy preference layout");
        unsigned enhanced=1;
        REQUIRE(config::decode(legacy,bytes,d,p,fallback,nullptr,&enhanced) && !enhanced);
        bytes=config::encode(p,d,legacy,1);
        memcpy(legacy+bytes,config::DefaultCatalog,sizeof(config::DefaultCatalog)-1);
        unsigned off=0;
        REQUIRE(config::decode(legacy,bytes+sizeof(config::DefaultCatalog)-1,d,p,fallback,&off,&enhanced));
        REQUIRE(off==bytes && enhanced==1 && p.theme==1 && p.startupTheme==1 && !p.startupGraphics);
        legacy[bytes-2]='2';
        REQUIRE(!config::decode(legacy,bytes,d,p,fallback,nullptr,&enhanced) && enhanced==1);
        auto otherConfig=[&](const char* s){
            return config::decodePart(config::OtherPart,s,unsigned(strlen(s)),d,p,refresh,fallback,&enhanced);
        };
        REQUIRE(otherConfig("Version=1\nAccent=2\nStartGraphics=1\n") && !enhanced);
        REQUIRE(otherConfig("Version=1\r\nAccent=1\r\nStartGraphics=0\r\nEnhancedUI=1\r\n") && enhanced && !p.theme);
        REQUIRE(otherConfig("Version=1\nAccent=1\nStartGraphics=0\nStartupTheme=1\n") && !enhanced && p.theme);
        for(unsigned profile=0;profile<=1;++profile) {
            const auto before=p;
            bytes=config::encodePart(config::OtherPart,p,d,other,profile);
            REQUIRE(bytes<sizeof other);
            REQUIRE(config::decodePart(config::OtherPart,other,bytes,d,p,refresh,fallback,&enhanced));
            REQUIRE(enhanced==profile && config::same(before,p) && p.theme==1);
        }
        const auto saved=p;
        REQUIRE(!otherConfig("Version=1\nAccent=2\nStartGraphics=1\nStartupTheme=0\nEnhancedUI=2\n"));
        REQUIRE(!otherConfig("Version=1\nAccent=2\nStartGraphics=1\nEnhancedUI=0\nEnhancedUI=1\n"));
        REQUIRE(!otherConfig("Version=1\nAccent=2\nStartGraphics=1\nEnhancedUI=0"));
        REQUIRE(!otherConfig("Version=1\nAccent=2\nStartGraphics=1\nEnhancedUI=bad\n"));
        REQUIRE(enhanced==1 && config::same(p,saved) && p.theme==saved.theme);
        REQUIRE(config::decodePart(config::TasksPart,"Version=1\nRefreshMs=500\n",24,d,p,refresh,fallback,&enhanced));
        REQUIRE(enhanced==1 && refresh==500);
        REQUIRE(read(config::TasksPart,"Version=1\nRefreshMs=500\n") && refresh==500);
        REQUIRE(!read(config::TasksPart,"Version=1\nRefreshMs=0\n") && refresh==500);
        char data[128];auto n=config::encodePart(config::MousePart,p,d,data);
        REQUIRE(n==strlen("Version=1\nMouseSpeed=2\n") && !memcmp(data,"Version=1\nMouseSpeed=2\n",n));
    }
    {
        settings::Catalog catalog;
        REQUIRE(catalog.parse(config::DefaultCatalog) && catalog.count==9);
        const Id providers[]={Id::DisplayConfig,Id::MouseConfig,Id::KeyboardConfig,Id::SystemInfo,Id::OtherConfig,Id::TaskManager,Id::AssociationConfig,Id::DeviceManager,Id::PowerConfig};
        static uint32_t pixels[44*44];static unsigned side;static bool outside;
        auto fill=[](int x,int y,int w,int h,unsigned color){
            if(x<0 || y<0 || w<=0 || h<=0 || x+w>int(side) || y+h>int(side)){outside=true;return;}
            for(int b=y;b<y+h;++b)for(int a=x;a<x+w;++a)pixels[b*44+a]=color;
        };
        for(unsigned i=0;i<9;++i){
            const auto& row=catalog.rows[i];Path path;Entry entry{};
            REQUIRE(row.iconProgram==providers[i] && Path::parse(row.program,path)==Error::ok);
            strcpy(entry.name,path.name());
            REQUIRE(icons::index(providers[i])==(i==8?int(icons::PowerArt):i==7?int(icons::DevicesArt):int(icons::DisplayArt)+int(i)));
            REQUIRE(icons::typeIcon(entry,path)==icons::FileIcon((i==8?16+int(icons::PowerArt):i==7?16+int(icons::DevicesArt):int(icons::FileIcon::DisplayApp)+int(i))));
        }
        for(unsigned size:{10u,16u,22u,28u,44u}){
            uint32_t hashes[9]{};side=size;
            for(unsigned i=0;i<9;++i){
                memset(pixels,0,sizeof pixels);outside=false;
                icons::application(fill,0,0,providers[i],int(size));
                unsigned coverage=0;uint32_t hash=2166136261u;
                for(auto pixel:pixels){coverage+=pixel!=0;hash=(hash^pixel)*16777619u;}
                REQUIRE(!outside && coverage>size*size/4);
                for(unsigned j=0;j<i;++j)REQUIRE(hashes[j]!=hash);hashes[i]=hash;
            }
        }
        REQUIRE(catalog.find("display") && file_open::same(catalog.find("display")->program,"C:\\OS\\Apps\\Settings\\dispcfg.app"));
        REQUIRE(catalog.find("Tasks") && file_open::same(catalog.find("Tasks")->program,"C:\\OS\\Apps\\Settings\\taskmgr.app"));
        std::string text=config::DefaultCatalog;
        auto pos=text.find("Enabled=1");
        text.replace(pos,9,"Enabled=0");
        pos=text.find("Order=60");
        text.replace(pos,8,"Order=1");
        REQUIRE(catalog.parse(text.c_str()) && catalog.count==8 && file_open::same(catalog.rows[0].key,"Tasks") && catalog.rows[0].iconProgram==Id::TaskManager && !catalog.find("Display"));
        text += "\n[Section.Bad]\nName=Bad\nProgram=C:\\OS\\System\\display.app\nEnabled=1\nOrder=100\n";
        REQUIRE(catalog.parse(text.c_str()) && catalog.count==9 && catalog.find("Bad"));
        Path p;REQUIRE(Path::parse(catalog.find("Bad")->program,p)==Error::ok && !module::settingsProvider(file_open::installed(p)));
        text += "\n[Section.Bad]\nName=Duplicate\nProgram=C:\\OS\\Apps\\Settings\\mouse.app\nEnabled=1\nOrder=2\n";
        REQUIRE(!catalog.parse(text.c_str()));
    }
    {
        using namespace os::app::settings;
        const VideoMode modes[]={{800,600,1},{1280,720,1},{320,200,2},{1280,1024,1},{1680,720,1},{1680,1050,1},{1920,1080,1},{1280,768,1}};
        unsigned list[DISPLAY_MODE_CAPACITY]{};
        REQUIRE(matches(modes,8,All,list)==8 && list[7]==7);
        REQUIRE(matches(modes,8,Standard,list)==1 && list[0]==0);
        REQUIRE(matches(modes,8,Wide,list)==2 && list[0]==1 && list[1]==6);
        REQUIRE(matches(modes,8,WideTall,list)==2 && list[0]==2 && list[1]==5);
        REQUIRE(matches(modes,8,Square,list)==1 && list[0]==3);
        REQUIRE(matches(modes,8,UltraWide,list)==1 && list[0]==4);
        REQUIRE(matches(modes,8,Other,list)==1 && list[0]==7);
    }
    // Native GUI policy is module capability + active display mode, not caller.
    for(const auto& spec:m::all) {
        const bool native=spec.id==Id::Manager || spec.id==Id::Editor || module::settingsClient(spec.id);
        REQUIRE(wantsNativeWindow({800,600,PIXEL_XRGB8888},spec.id)==native);
        REQUIRE(!wantsNativeWindow({},spec.id));
        REQUIRE(!wantsNativeWindow({320,200,PIXEL_RGB332},spec.id));
    }
    {
        DoubleClick clicks;
        Pointer down{};down.x=30;down.y=40;down.buttons=down.pressed=1;
        Pointer up=down;up.buttons=up.pressed=0;
        REQUIRE(!clicks.press(2,down,100));
        REQUIRE(!clicks.press(2,down,105)); // no release
        clicks.observe(up);
        REQUIRE(clicks.press(2,down,155)); // inclusive 500 ms
        REQUIRE(!clicks.press(2,down,156)); // third press starts a new pair
        clicks.observe(up);
        REQUIRE(!clicks.press(2,down,207)); // too slow
        clicks.observe(up);
        REQUIRE(!clicks.press(3,down,210)); // different item
        clicks.observe(up);
        Pointer moved=up;moved.x+=6;clicks.observe(moved);
        REQUIRE(!clicks.press(3,down,215)); // drag or large pointer movement
        clicks.observe(up);clicks.reset();
        REQUIRE(!clicks.press(3,down,220)); // focus or listing change
        clicks.observe(up);clicks.reset();
        REQUIRE(!clicks.press(3,down,UINT32_MAX-5));clicks.observe(up);
        REQUIRE(clicks.press(3,down,4)); // timer wraparound
        REQUIRE(!clicks.press(0,down,10));
        Pointer right=up;right.buttons=right.pressed=2;clicks.observe(right);
        REQUIRE(!clicks.press(0,down,12)); // interrupted by another button
    }
    unsigned folders[8]{};
    for (const auto& spec:m::all) {
        const auto folder=m::location(spec.id);
        REQUIRE(folder!=m::Folder::Unknown);
        ++folders[unsigned(folder)];
        const char* names[]={"","DRIVERS","LIBS","APPS","SYSTEM","TOOLS","APPS\\SETTINGS","LIBS\\FILETYPES"};
        REQUIRE(std::string(spec.path)==std::string("C:\\OS\\")+names[unsigned(folder)]+"\\"+spec.name);
    }
    REQUIRE(folders[1]==8 && folders[2]==7 && folders[3]==4 && folders[4]==12 && folders[5]==7 && folders[6]==9 && folders[7]==6);
    REQUIRE(m::location(Id::UiFx)==m::Folder::LIBS && !m::formatLibrary(Id::UiFx));
    {
        using namespace os::user;
        PanelRequest q{1,800,600,PIXEL_XRGB8888,0,0,uint32_t(Action::Shell),-1,-1};
        PanelResponse r{};r.token=1;r.result=-1;r.count=1;
        r.commands[0]={PanelFill,0x123456,0,568,800,32,{}};
        REQUIRE(os::panel::valid(q,r));
        r.commands[0].y=0; REQUIRE(!os::panel::valid(q,r));
        r.commands[0].y=568;r.commands[0].w=801;REQUIRE(!os::panel::valid(q,r));
        r.commands[0].w=800;r.token=2;REQUIRE(!os::panel::valid(q,r));
        r.token=1;r.count=PanelCommands+1;REQUIRE(!os::panel::valid(q,r));
        r.count=1;r.commands[0].kind=PanelText;std::memset(r.commands[0].text,'A',PanelTextBytes);
        REQUIRE(!os::panel::valid(q,r));
 q.x=50;q.y=580;r.count=0;r.result=-1;REQUIRE(os::panel::valid(q,r));
 r.result=2;REQUIRE(!os::panel::valid(q,r));
        r.result=3;REQUIRE(!os::panel::valid(q,r));
        r.result=0;r.count=1;REQUIRE(!os::panel::valid(q,r));
        q.x=q.y=-1;r={};r.token=q.token;r.result=-1;r.surfaceToken=5;
        REQUIRE(os::panel::valid(q,r));
        r.count=1;r.commands[0]={PanelFill,0x123456,0,568,800,32,{}};
        REQUIRE(!os::panel::valid(q,r)); // same bar cannot be drawn twice
        q.program=PanelManaged;r.count=0;q.slots=3;q.focus=1;REQUIRE(os::panel::valid(q,r));
        q.focus=PanelSlots+1;REQUIRE(!os::panel::valid(q,r));q.focus=1;
        r.surfaceToken=0;r.result=PanelFallback;REQUIRE(os::panel::valid(q,r));
        r.result=-1;REQUIRE(!os::panel::valid(q,r));
        q.program=uint32_t(Action::Shell);q.x=20;q.y=580;r.surfaceToken=5;REQUIRE(!os::panel::valid(q,r));
    }
    for (const auto& spec : m::all) {
        std::vector<uint8_t> data(8192);
        auto put=[&](m::Field slot,uint32_t n) {
            for (int j=0;j<4;++j) data[slot*4+j]=uint8_t(n>>(j*8));
        };
        auto seal=[&] {
            put(m::Checksum,0);
            uint32_t total=0;
            for (size_t i=0;i<data.size()/4;++i) total+=m::word(data.data(),i);
            put(m::Checksum,0u-total);
        };
        put(m::Signature,m::Magic); put(m::Size,(uint32_t)data.size());
        put(m::EntryPoint,spec.base+4096); put(m::Version,m::Abi);
        put(m::Machine,m::I386); put(m::Identity,uint32_t(spec.id));
        put(m::Kind,uint32_t(spec.role)); put(m::Base,spec.base); put(m::WritableRva,8192);
        {
            put(m::FixupCount,1); put(m::Fixups,4101);
            for (unsigned j=0;j<4;++j) data[4101+j]=uint8_t((spec.base+4120)>>(8*j));
        }
        seal();
        REQUIRE(m::valid(spec,data.data(),data.size()));
        {
            auto place=m::placeImage;
            auto moved=data;
            REQUIRE(place(spec,moved.data(),moved.size(),0x200000)==0x201000);
            REQUIRE(m::word(moved.data()+4101,0)==0x201018);
            moved=data;
            REQUIRE(place(spec,moved.data(),moved.size(),0xc0000000)==0xc0001000);
            REQUIRE(m::word(moved.data()+4101,0)==0xc0001018);
            REQUIRE(!place(spec,data.data(),data.size(),0x2fff));
            REQUIRE(!place(spec,data.data(),data.size(),0xfffff000u));
            put(m::FixupCount,2);
            for (uint32_t bad : {0u,4095u,4101u,4104u,8189u,UINT32_MAX}) {
                put(static_cast<m::Field>(m::Fixups+1),bad); seal();
                auto copy=data;
                REQUIRE(!place(spec,data.data(),data.size(),0x100000));
                REQUIRE(data==copy);
            }
            put(m::FixupCount,1); put(static_cast<m::Field>(m::Fixups+1),0); seal();
        }
        REQUIRE(!m::valid(spec,data.data(),data.size()-1));
        REQUIRE(!m::valid(spec,data.data(),spec.capacity()+512));
        data.back()=1;
        REQUIRE(!m::valid(spec,data.data(),data.size()));
        data.back()=0;
        for (auto field : {m::Signature,m::Version,m::Base,m::Machine,m::Identity,m::Kind,m::Size,m::EntryPoint,m::WritableRva}) {
            uint32_t old=m::word(data.data(),field);
            put(field,0); seal();
            REQUIRE(!m::valid(spec,data.data(),data.size()));
            put(field,old);
        }
        put(m::EntryPoint,spec.base+(uint32_t)data.size()); seal();
        REQUIRE(!m::valid(spec,data.data(),data.size()));
    }
    char content[70000]{};
    TextBuffer b{content,0,0,false,sizeof content};
    const std::string before=u8"Звіт📂\r\n";
    std::memcpy(b.data,before.data(),before.size());
    b.length=b.cursor=before.size();
    REQUIRE(b.valid());
    b.erase(); REQUIRE(b.length==before.size()-2);
    b.erase(); REQUIRE(b.length==before.size()-6);
    b.erase(); REQUIRE(b.length==before.size()-8);
    b.cursor=0;
    REQUIRE(b.insert('x') && b.insert('\n') && b.valid());
    REQUIRE(b.cursor==3 && b.next(1)==3 && b.next(3)==5);
    b.length=1; b.data[0]=0; REQUIRE(!b.valid());
    b.data[0]=char(0xd0); REQUIRE(!b.valid());
    b.length=b.cursor=b.capacity-1; REQUIRE(!b.insert('\n') && b.insert('a') && !b.insert('b'));
    // Reverse and forward selections are byte ranges on UTF-8/CRLF boundaries.
    char selected[24]={'a',char(0xd0),char(0x90),'\r','\n','z'};
    TextBuffer sel{selected,6,6,false,sizeof selected};
    sel.move(sel.previous(),true);sel.move(sel.previous(),true);
    REQUIRE(sel.start()==3 && sel.end()==6 && sel.selectionBytes()==3);
    sel.move(sel.previous(),true);REQUIRE(sel.start()==1 && sel.valid());
    REQUIRE(!sel.replace("x",sizeof selected) && sel.length==6 && sel.selectionBytes()==5 && !sel.dirty);
    REQUIRE(sel.replace("\xd0\x91",2) && sel.valid() && sel.length==3 && sel.cursor==3 && !sel.selected());
    REQUIRE(std::string(sel.data,sel.length)=="a\xd0\x91");
    sel.selectAll();REQUIRE(sel.insert('x') && sel.length==1 && sel.data[0]=='x');
    sel.move(0);sel.eraseForward();REQUIRE(!sel.length && !sel.selected());
    REQUIRE(sel.replace("\rA\n",3));sel.move(1);sel.move(2,true);sel.erase();
    REQUIRE(sel.length==2 && sel.cursor==2 && sel.next(0)==2 && sel.valid());
    Path p;
    REQUIRE(Path::parse("c:/Os/Apps/FILES.APP",p)==Error::ok && systemPath(p));
    REQUIRE(Path::parse("C:/OS2",p)==Error::ok && !systemPath(p));
    REQUIRE(Path::parse("D:/OS",p)==Error::ok && !systemPath(p));
    Services incompatible{};
    Session session{};
    REQUIRE(desktop_main(&incompatible,session)==Action::Rejected);
    REQUIRE(manager_main(&incompatible,session)==Action::Rejected);
    REQUIRE(editor_main(&incompatible,session)==Action::Rejected);
    REQUIRE(shell_main(&incompatible,session)==Action::Rejected);
    REQUIRE(settings_main(&incompatible,session)==Action::Rejected);
}


namespace {
constexpr VideoMode modes[]={{800,600,PIXEL_XRGB8888},{1024,768,PIXEL_XRGB8888},
                             {640,480,PIXEL_XRGB8888},{320,200,PIXEL_RGB332}};
VideoMode current;
}
void displayTests() {
    {
        VideoMode modes[]={{800,600,PIXEL_XRGB8888},{1024,768,PIXEL_XRGB8888}};
        Display d{};d.modes=modes;d.count=2;
        Preferences p{2,2,1,1},out{};
        char bytes[config::Capacity];auto len=config::encode(p,d,bytes);bool fallback=false;
        REQUIRE(config::decode(bytes,len,d,out,fallback) && config::same(p,out) && !fallback);
        VideoMode reordered[]={modes[1],modes[0]};d.modes=reordered;
        REQUIRE(config::decode(bytes,len,d,out,fallback) && out.videoMode==0 && out.accent==2 && out.pointerSpeed==2 && out.startupGraphics==1 && !fallback);
        d.modes=modes;d.count=1;
        REQUIRE(config::decode(bytes,len,d,out,fallback) && out.videoMode==0 && fallback);
        const auto before=out;
        REQUIRE(!config::decode(bytes,len-1,d,out,fallback) && config::same(before,out));
        bytes[17]='9';
        REQUIRE(!config::decode(bytes,len,d,out,fallback) && config::same(before,out));
        const uint32_t values[]={1,116,1024,64384,1023};
        const char* expected[]={"0.00","0.11","1.00","62.88","1.00"};
        for(unsigned i=0;i<5;++i){char s[24];*settings::mib(s,values[i])=0;REQUIRE(std::string(s)==expected[i]);}
    }
    // The table is valid at its minimum and at wide desktop resolutions.
    for(int w : {368,499,500,628,1280,1748}) {
        const GdiRect b{158,41,w,315};
        const settings::TaskColumns c(b);
        REQUIRE(c.id.x+c.id.w<=c.iconX);
        REQUIRE(c.iconX+c.IconSize<c.name.x && c.name.x+c.name.w<=c.state.x);
        REQUIRE(c.name.w>=12*GUI_FONT_W && c.state.w>=7*GUI_FONT_W);
        REQUIRE(c.state.x+c.state.w<=c.cpu.x && c.cpu.x+c.cpu.w<=c.ram.x);
        REQUIRE(c.ram.x+c.ram.w<=b.x+b.w && c.cpu.w>=4*GUI_FONT_W && c.ram.w>=7*GUI_FONT_W);
        REQUIRE((c.compact?c.ring.w==0:c.ring.w>=4*GUI_FONT_W) && c.per>0);
        REQUIRE(c.firstY+int(c.per)*c.RowHeight<=b.y+b.h-54);
    }
    // Measured samples are keyed by stable PID, independent of list order.
    {
        using namespace settings;
        static TaskInfo data[3];static TaskTotals totals;
        static uint32_t terminated;terminated=0;
        data[0]={};data[0].id=10;data[0].program=Id::Cpu;data[0].flags=TaskEndable;data[0].cpuTicks=20;
        data[1]={};data[1].id=20;data[1].program=Id::Settings;data[1].ramKiB=128;
        data[2]={};data[2].id=30;data[2].program=Id::Taskbar;data[2].flags=TaskSystem;
        totals={100,30,1024,768};
        TaskApi api{};
        api.snapshot=[](TaskInfo* out,unsigned cap,TaskTotals& t){for(unsigned i=0;i<3 && i<cap;++i)out[i]=data[i];t=totals;return 3u;};
        api.terminate=[](uint32_t pid){terminated=pid;return user::Ok;};
        TaskMonitor m;m.refresh(api);REQUIRE(m.count==2 && m.selected==10 && !m.valid && m.ramPercent()==25);
        totals.ticks+=100;totals.busyTicks+=65;data[0].cpuTicks+=60;
        const auto temp=data[0];data[0]=data[1];data[1]=temp;
        m.refresh(api);REQUIRE(m.valid && m.overallCpu==65 && m.find(10)->cpu==60 && m.selected==10 && m.rows[0].info.id==10);
        m.end(api);REQUIRE(m.confirm==10 && !terminated);m.end(api);REQUIRE(terminated==10 && !m.confirm);
        m.changeFilter(TaskSystemFilter);m.refresh(api);REQUIRE(m.count==1 && m.selected==30 && !m.canEnd());
        REQUIRE(percent(0,0)==0 && percent(200,100)==100 && percent(1,3)==33);
    }
    // Known icons, document titles unrelated to the program, and generic
    // icons are rendered inside the stable task buttons at all densities.
    for(unsigned count : {1u,3u,16u}) {
        const desktop::Layout l({800,600,PIXEL_XRGB8888});
        std::vector<uint32_t> pixels(800*600);
        Framebuffer fb={{800,600,PIXEL_XRGB8888},reinterpret_cast<uint8_t*>(pixels.data()),3200,unsigned(pixels.size()*4)};
        REQUIRE(raster_bind(&fb));
        const Id ids[]={Id::Editor,Id::Manager,Id::Settings,Id::Window};
        const unsigned colors[]={0xf5faff,0xffca67,0x41b7c1,0xe5eff8};
        for(unsigned i=0;i<count;++i) {
            bool caption=false;
            desktop::panelTaskIcon(l,0,i,"Arbitrary document.txt",i==0,raster_fill,
                [&](int x,int y,int w,unsigned,const char*) {
                    auto b=l.taskButton(i,count);
                    REQUIRE(x>=b.x && y>=b.y && x+w<=b.x+b.w);caption=true;
                },(1u<<count)-1,ids[i%4]);
            REQUIRE(caption==(count!=16));
            const auto b=l.taskButton(i,count);
            bool found=false;
            for(int y=b.y;y<b.y+b.h;++y)
                for(int x=b.x;x<b.x+b.w;++x)if(pixels[y*800+x]==colors[i%4])found=true;
            REQUIRE(found);
        }
        raster_release();
    }
    constexpr uint32_t guard=0xdea17eed;
    std::vector<uint32_t> words(2+16*23,guard);
    Framebuffer surface={{19,16,PIXEL_XRGB8888},
        reinterpret_cast<uint8_t*>(words.data()+1),23*4,16*23*4};
    Framebuffer bad=surface;
    --bad.capacity;
    REQUIRE(!raster_bind(&bad));
    bad=surface; bad.pitch=18*4;
    REQUIRE(!raster_bind(&bad));
    bad=surface; ++bad.pixels;
    REQUIRE(!raster_bind(&bad));
    bad=surface; bad.mode.format=0;
    REQUIRE(!raster_bind(&bad));
    REQUIRE(raster_bind(&surface));
    raster_fill(-5,-5,1000,1000,0xff135799);
    raster_fill(-1,-1,2,2,0xabcdef);
    REQUIRE(words[1]==0xabcdef && words[2]==0x135799);
    raster_text(-1,12,0xfefefe,"Test");
    raster_text(18,-2,0xffffff,"...");
    auto before=words;
    raster_cursor(1,0);
    REQUIRE(words!=before);
    raster_cursor(3,2);
    raster_cursor(18,15);
    raster_cursor(-1,-1);
    REQUIRE(words==before && words.front()==guard && words.back()==guard);
    for (unsigned y=0;y<16;++y)
        for (unsigned x=19;x<23;++x) REQUIRE(words[1+y*23+x]==guard);
    raster_release();
    raster_fill(0,0,1,1,0);
    REQUIRE(words==before);
    uint8_t indexed[8]={};
    Framebuffer low={{3,2,PIXEL_RGB332},indexed,4,sizeof indexed};
    REQUIRE(raster_bind(&low));
    raster_fill(0,0,3,2,0xff0000);
    raster_fill(1,0,1,2,0x00ff00);
    raster_fill(2,0,1,2,0x0000ff);
    raster_cursor(0,0); raster_cursor(-1,-1);
    for (int i : {0,4})
        REQUIRE(indexed[i]==224 && indexed[i+1]==28 && indexed[i+2]==3 && !indexed[i+3]);
    raster_release();

    // Character cells stay in the portable console. Panning redraws a
    // previously hidden cell without changing the logical 80x25 screen.
    std::vector<uint32_t> pixels32(32*24,guard);
    Framebuffer consoleFb={{32,24,PIXEL_XRGB8888},
        reinterpret_cast<uint8_t*>(pixels32.data()),32*4,32*24*4};
    REQUIRE(raster_bind(&consoleFb));
    uint8_t font[256*16]{};
    for (int i=0;i<16;++i) font[0x80*16+i]=0x80;
    ConsoleView view{2,2,8,8,2,2,0,0};
    console_view(&view,1);
    console_write(0,0,1,0x1f,"\x80");
    console_write(40,0,1,0x31," ");
    console_present(font);
    REQUIRE(pixels32[2*32+2]==0xf2f7ff && pixels32[2*32+3]==0x182c44);
    REQUIRE(pixels32[0]==guard);
    auto snapshot=pixels32;
    console_present(font);
    REQUIRE(pixels32==snapshot);
    view.firstColumn=40;
    console_view(&view,0);
    console_present(font);
    REQUIRE(pixels32[2*32+2]==0x45cfc0);
    console_view(nullptr,0);
    raster_release();

    Display d{};
    d.modes=modes;
    d.count=4;
    d.begin=[](unsigned i,VideoMode* out) {
        if (i!=3) return 0;
        *out=modes[i];
        return 1;
    };
    d.end=[](){};
    VideoMode result{};
    unsigned requested=0;
    REQUIRE(desktop::open(d,requested,result) && requested==3 && result.width==320);
    char name[32];
    desktop::describe(result,name);
    REQUIRE(std::strcmp(name,"320x200x8")==0);
    Services api{};
    api.abi=OS_MODULE_ABI; api.bytes=sizeof api; api.display=&d;
    for (auto mode : modes) {
        desktop::Layout l(mode);
        desktop::WindowLayout win(mode);
        auto v=win.view;
        REQUIRE(win.frame.y>=0 && win.frame.x>=0 &&
                win.frame.x+win.frame.w<=l.width && win.frame.y+win.frame.h<=l.barY);
        REQUIRE(v.columns>0 && v.columns<=80 && v.rows>0 && v.rows<=25);
        REQUIRE(mode.width==320 || (v.columns==80 && v.rows==25));
        Bar close{mode,0,0,win.close.x,win.close.y,Action::Files};
        REQUIRE(panel_main(&api,close)==0);
        for (int i=0;i<3;++i) {
            auto b=l.taskButton(i,3),a=l.icon(i);
            REQUIRE(a.x>=0 && a.y>=0 && a.x+a.w<=l.width && a.y+a.h<=l.barY);
            REQUIRE(b.x>=0 && b.y>l.barY && b.x+b.w<=l.width && b.y+b.h<=l.height);
            REQUIRE(a.w>=desktop::labelWidth(i));
            Bar bar{mode,0,0,b.x,b.y};
            REQUIRE(panel_main(&api,bar)==-1);
            bar.clickX=b.x+b.w-1;
            bar.clickY=b.y+b.h-1;
            REQUIRE(panel_main(&api,bar)==-1);
            ++bar.clickY;
            REQUIRE(panel_main(&api,bar)==-1);
            REQUIRE(!a.contains(a.x+a.w,a.y) && !a.contains(a.x,a.y+a.h));
        }
    }
}

// Run the real portable session and apps over fresh host-backed FatFs volumes.
// The loader, keyboard, video and speaker here do not emulate machine code.
namespace {
std::vector<Id> loaded;
std::string logText;
unsigned step,entered,restored;
bool pixels,heard,windowOpen;
BlockDevice* systemDisk;
int (*realSync)(void*);
unsigned shutdownKeys,failedSyncs;
unsigned profileSyncs;
int failFirstProfileSync(void* context) {
    return ++profileSyncs==1?-1:realSync(context);
}
void checkProfileSave() {
    // Inject a failed FAT32 settings replacement while the real session is
    // active. Only a confirmed save may change the requested reboot profile.
    REQUIRE(!uiProfile() && !selectUiProfile(2));
    Path p;REQUIRE(Path::parse(config::paths[config::OtherPart],p)==Error::ok);
    auto diskProfile=[&](){
        char data[128];size_t got=0;
        REQUIRE(kernelFiles()->read(p,data,sizeof data,got)==Error::ok);
        return std::string(data,got);
    };
    const auto old=diskProfile();
    systemDisk->sync=failFirstProfileSync;
    REQUIRE(!selectUiProfile(1));
    systemDisk->sync=realSync;
    REQUIRE(profileSyncs && preferencesSaveFailed() && !uiProfile() && diskProfile()==old);
    REQUIRE(selectUiProfile(1) && !preferencesSaveFailed() && uiProfile()==user::UiNextEnhanced);
    REQUIRE(diskProfile()=="Version=1\nAccent=0\nStartGraphics=0\nStartupTheme=0\nEnhancedUI=1\n");
    REQUIRE(selectUiProfile(0) && !uiProfile());
    REQUIRE(diskProfile()=="Version=1\nAccent=0\nStartGraphics=0\nStartupTheme=0\nEnhancedUI=0\n");
}
int failOneShutdown(void*) {
    REQUIRE(shutdownKeys==1 && !failedSyncs);
    ++failedSyncs;
    return -1;
}
const int keys[]={K_DOWN,K_ENTER,K_F3,'h','e','l','l','o','.','t','x','t',K_ENTER,K_ESC,
                  K_UP,K_ENTER,K_ENTER,K_F4,'!',K_F2,K_ESC, K_F8,'1','3',K_ESC,
                  K_F9,K_F6,K_POINTER,K_POINTER,K_POINTER,K_POINTER,'4',K_ESC,K_ENTER,K_F4,K_ESC,K_ESC,K_ESC, K_F10,K_F10};
int event(Pointer* p) {
    REQUIRE(step<sizeof(keys)/sizeof(keys[0]));
    if(!step)checkProfileSave();
    int key=keys[step++];
    if (key==K_POINTER) {
        REQUIRE(p && pixels);
        desktop::Layout l(current);
        auto b=l.icon(2);
        static unsigned mouseStep=0;
        if(!mouseStep)*p={b.x+b.w/2-l.width/2,b.y+b.h/2-l.height/2,1};
        else *p={0,0,(mouseStep&1)?0u:1u}; // release, second press, release
        ++mouseStep;
    }
    if (key==K_F10) {
        if (++shutdownKeys==1) systemDisk->sync=failOneShutdown;
        else {
            REQUIRE(failedSyncs==1 && logText.find("SYNC C Disk I/O error")!=std::string::npos);
            systemDisk->sync=realSync;
        }
    }
    return key;
}
int video(Devices* d) {
    REQUIRE(accepts_devices(d));
    d->display.screen=[](int x,int y,int n,unsigned,const char*) {
        REQUIRE((!pixels || windowOpen) && x>=0 && x<80 && y>=0 && y<25 && n>0);
    };
    d->display.glyph=[](uint8_t,uint8_t)->uint8_t {return 0;};
    d->display.modes=modes;
    d->display.count=4;
    d->display.begin=[](unsigned i,VideoMode* actual) {
        REQUIRE(!pixels && i<4 && actual);
        ++entered;
        *actual=current=modes[i];
        pixels=true;
        return 1;
    };
    d->display.end=[]() {
        if (pixels) ++restored;
        pixels=false;
        windowOpen=false;
    };
    d->display.console=[](const ConsoleView* view,int){ REQUIRE(pixels); windowOpen=view!=nullptr; };
    d->display.present=[](){ REQUIRE(pixels); };
    d->display.cursor=[](int,int){ REQUIRE(pixels); };
    d->display.fill=[](int,int,int,int,unsigned){ REQUIRE(pixels); };
    d->display.text=[](int,int,unsigned,const char*){ REQUIRE(pixels); };
    return DRIVER_READY;
}
int input(Devices* d) {
    d->input={event,1};
    return DRIVER_READY;
}
int sound(Devices* d) {
    d->sound.tone=[](unsigned hz){ if (hz==440) heard=true; };
    return DRIVER_READY;
}
int absent(Devices*) { return DRIVER_ABSENT; }
Code load(Files&,Id id) {
    loaded.push_back(id);
    switch (id) {
    case Id::Video: return reinterpret_cast<Code>(video);
    case Id::Input: return reinterpret_cast<Code>(input);
    case Id::Audio: return reinterpret_cast<Code>(sound);
    case Id::Network: return reinterpret_cast<Code>(absent);
    case Id::Conio: return reinterpret_cast<Code>(conio_main);
    case Id::Tui: return reinterpret_cast<Code>(tui_main);
    case Id::Gdi: return nullptr; // user library is not loaded as a resident module
    case Id::Gui: return nullptr; // user library is not loaded as a resident module
    case Id::ClipboardLib: return nullptr;
    case Id::SystemLib: return nullptr;
    case Id::Format: case Id::FmtTxt: case Id::FmtBmp: case Id::FmtPng: case Id::FmtJpeg: case Id::FmtSvg:
    case Id::UiFx: case Id::Preview: return nullptr;
    case Id::Home: return reinterpret_cast<Code>(desktop_main);
    case Id::Manager: return reinterpret_cast<Code>(manager_main);
    case Id::Editor: return reinterpret_cast<Code>(editor_main);
    case Id::Settings: return reinterpret_cast<Code>(settings_main);
    case Id::Desktop: return reinterpret_cast<Code>(shell_main);
    case Id::Taskbar: return reinterpret_cast<Code>(panel_main);
    }
    return nullptr;
}
}
void sessionTest(bool write) {
    host::Image c,d;
    FatVolume a(0),b(1);
    REQUIRE(c.open(host::Disk::fat32,false,!write) && d.open(host::Disk::exfat,false,!write));
    REQUIRE(!block_bind(0,&c.device) && !block_bind(1,&d.device));
    if (write) {
        // Host session test uses real directory entries but host function
        // pointers in place of guest module binaries.
        {
            Files fs;
            Path p;
            REQUIRE(fs.mount('C',a)==Error::ok);
            REQUIRE(Path::parse("C:/OS",p)==Error::ok && fs.mkdir(p)==Error::ok);
            REQUIRE(Path::parse(config::Directory,p)==Error::ok && fs.mkdir(p)==Error::ok);
            const std::string catalogue=std::string(config::CatalogHeader)+config::DefaultCatalog;
            REQUIRE(Path::parse(config::PathName,p)==Error::ok && fs.create(p,catalogue.data(),catalogue.size())==Error::ok);
            constexpr char oldOther[]="Version=1\nAccent=0\nStartGraphics=0\n";
            REQUIRE(Path::parse(config::paths[config::OtherPart],p)==Error::ok && fs.create(p,oldOther,sizeof oldOther-1)==Error::ok);
            REQUIRE(Path::parse("C:/OS/APPS",p)==Error::ok && fs.mkdir(p)==Error::ok);
            REQUIRE(Path::parse("C:/OS/APPS/Settings",p)==Error::ok && fs.mkdir(p)==Error::ok);
            REQUIRE(Path::parse("C:/OS/SYSTEM",p)==Error::ok && fs.mkdir(p)==Error::ok);
            REQUIRE(Path::parse("C:/OS/TOOLS",p)==Error::ok && fs.mkdir(p)==Error::ok);
            REQUIRE(Path::parse("C:/OS/LIBS",p)==Error::ok && fs.mkdir(p)==Error::ok);
            REQUIRE(Path::parse("C:/OS/LIBS/FileTypes",p)==Error::ok && fs.mkdir(p)==Error::ok);
            for (const auto& spec:module::all) if (spec.role!=module::Role::Driver) {
                REQUIRE(Path::parse(spec.path,p)==Error::ok && fs.create(p,"x",1)==Error::ok);
            }
            REQUIRE(Path::parse(desktop::Folder,p)==Error::ok && fs.mkdir(p)==Error::ok);
            for(const char* name:{"FILES","EDITOR","SETTINGS"}){
                const std::string path=std::string("C:\\DESKTOP\\")+name+".LNK";
                const std::string data=std::string("OSLINK1\nC:\\OS\\APPS\\")+name+".APP\n";
                REQUIRE(Path::parse(path.c_str(),p)==Error::ok && fs.create(p,data.data(),data.size())==Error::ok);
            }
            REQUIRE(fs.unmount('C')==Error::ok);
        }
        systemDisk=&c.device;
        realSync=systemDisk->sync;
        Platform platform{load,[](const char* s){logText+=s;},[]{}};
        static unsigned allocated=0,released=0;
        const OsMemory memory{
            [](uint32_t bytes){ ++allocated; return std::calloc(1,bytes); },
            [](void* base){ ++released; std::free(base); return 1; },nullptr
        };
        platform.appMemory=&memory;
        const DriveMount mounts[]={{'C',&a},{'D',&b}};
        REQUIRE(runSession(platform,mounts,2)==1);
        REQUIRE(allocated==4 && released==allocated);
        const std::vector<Id> expected={Id::Video,Id::Input,Id::Audio,Id::Network,Id::Conio,Id::Tui,Id::Home,Id::Editor,Id::Home,Id::Manager,
            Id::Editor,Id::Manager,Id::Settings,Id::Manager,Id::Taskbar,Id::Desktop,
            Id::Desktop,Id::Settings,Id::Desktop,Id::Manager,Id::Editor,Id::Manager,Id::Desktop,Id::Home};
        REQUIRE(loaded==expected);
        REQUIRE(heard && entered==3 && restored==3 && !pixels);
        REQUIRE(logText.find("SHELL 800x600x32 TASKBAR")!=std::string::npos);
        REQUIRE(logText.find("SHELL 1024x768x32 TASKBAR")!=std::string::npos);
        REQUIRE(logText.find("SHELL 640x480x32 TASKBAR")!=std::string::npos);
        REQUIRE(logText.find("WINDOW Files")!=std::string::npos && logText.find("WINDOW Editor")!=std::string::npos);
        REQUIRE(shutdownKeys==2 && failedSyncs==1);
        REQUIRE(step==sizeof(keys)/sizeof(keys[0]));
        REQUIRE(logText.find("EDITOR OPEN")!=std::string::npos && logText.find("EDIT C:\\hello.txt")!=std::string::npos);
        REQUIRE(logText.find("SAVED C:\\HELLO.TXT")!=std::string::npos);
        REQUIRE(logText.find("SYNC C OK\r\nSYNC D OK")!=std::string::npos);
        REQUIRE(a.unmount()==Error::ok && b.unmount()==Error::ok);
    } else {
        Files fs;
        REQUIRE(fs.mountedMask()==0);
        REQUIRE(fs.mount('C',a)==Error::ok);
        REQUIRE(fs.mountedMask()==(uint32_t(1)<<2));
        Path p;
        REQUIRE(Path::parse("C:/HELLO.TXT",p)==Error::ok);
        char data[100]; size_t got=0;
        REQUIRE(fs.read(p,data,sizeof data,got)==Error::ok);
        REQUIRE(std::string(data,got)=="Hello from OS!\r\nThis file lives on C: (FAT32).\r\n"
            "Try F5 to copy it to D: (exFAT).\r\n!");
        REQUIRE(fs.unmount('C')==Error::ok && !fs.mountedMask());
    }
    block_detach(0); block_detach(1);
    REQUIRE(c.close() && d.close());
}


// A portable browser test with a mock storage table of 26 drives. No real
// device is opened. Exercise enumeration, second page, 64-bit sizes, path
// clipboard and reopening the program after Settings.
namespace {
std::vector<int> browserKeys;
size_t browserAt;
std::vector<Pointer> browserPointers;
size_t browserPointerAt;
std::string browserLog;
char cells[25][81];
uint32_t browserMask;
unsigned copyCalls;
Path copiedFrom,copiedTo;
int browserEvent(Pointer* p) {
    REQUIRE(browserAt<browserKeys.size());
    int k=browserKeys[browserAt++];
    if (k==K_POINTER) {
        REQUIRE(p);
        if(!browserPointers.empty()) { REQUIRE(browserPointerAt<browserPointers.size()); *p=browserPointers[browserPointerAt++]; }
        else { *p={}; p->pressed=1; p->row=5; p->column=8; }
    }
    return k;
}
void browserScreen(int x,int y,int n,unsigned,const char* s) {
    REQUIRE(x>=0 && y>=0 && y<25 && n>0 && x+n<=80);
    for(int i=0;i<n;++i) cells[y][x+i]=*s ? *s++ : ' ';
    cells[y][80]=0;
}
}
void browserTest() {
    Display d{};
    d.screen=browserScreen;
    d.glyph=[](uint8_t,uint8_t)->uint8_t{return 0;};
    Services api{};
    api.abi=OS_MODULE_ABI; api.bytes=sizeof api; api.display=&d;
    api.event=browserEvent;
    OsConio conio{};
    const ConioHost host{OS_CONIO_ABI,sizeof(ConioHost),d.screen,d.glyph,browserEvent};
    REQUIRE(conio_main(&host,&conio) && conio_valid(&conio));
    api.conio=&conio;
    OsTui tui{OS_TUI_ABI,sizeof(OsTui)};
    REQUIRE(tui_main(&conio,&tui) && tui_valid(&tui));
    api.tui=&tui;
    api.log=[](const char* s){browserLog+=s;};
    api.fs.mountedMask=[](){return browserMask;};
    api.fs.space=[](char drive,Space& s) {
        REQUIRE(drive>='A' && drive<='Z');
        REQUIRE(browserMask&(uint32_t(1)<<(drive-'A')));
        s={drive=='C'?"FAT32":"exFAT",FileSize(1)<<42,FileSize(1)<<41};
        return Error::ok;
    };
    api.fs.list=[](const Path& p,Visitor fn,void* ctx) {
        REQUIRE(p.root());
        Entry e{};
        std::memcpy(e.name,"FILE.TXT",9);
        e.size=UINT64_MAX;
        fn(ctx,e);
        return Error::ok;
    };
    api.fs.copy=[](const Path& a,const Path& b,Replace,Error*) {
        ++copyCalls; copiedFrom=a; copiedTo=b; return Error::ok;
    };
    api.fs.describe=message;

    // 26 drive rows, all distinct; scroll beyond the initial 16.
    Session state{};
    browserMask=(uint32_t(1)<<26)-1;
    browserAt=0;
    browserKeys.assign(25,K_DOWN);
    browserKeys.insert(browserKeys.end(),{K_ENTER,K_F5,K_F8});
    REQUIRE(manager_main(&api,state)==Action::Settings && browserAt==browserKeys.size());
    REQUIRE(std::strcmp(state.browser.directory.text(),"Z:\\")==0);
    REQUIRE(std::strcmp(state.browser.clipboard.text(),"Z:\\FILE.TXT")==0);
    REQUIRE(std::strstr(cells[4],"18446744073709551615"));
    REQUIRE(copyCalls==0);
    // A second launch (e.g. returning from Settings). Back to drive list
    // keeps Z selected; navigate to C and paste there, preserving clipboard.
    browserAt=0;
    browserKeys={K_BACK};
    browserKeys.insert(browserKeys.end(),23,K_UP);
    browserKeys.insert(browserKeys.end(),{K_ENTER,K_F6,K_F10});
    REQUIRE(manager_main(&api,state)==Action::Shutdown && browserAt==browserKeys.size());
    REQUIRE(copyCalls==1);
    REQUIRE(std::strcmp(copiedFrom.text(),"Z:\\FILE.TXT")==0 &&
            std::strcmp(copiedTo.text(),"C:\\FILE.TXT")==0);
    REQUIRE(browserLog.find("SELECT Z:")!=std::string::npos &&
            browserLog.find("COPY Z:\\FILE.TXT -> C:\\FILE.TXT")!=std::string::npos);

    // Non-contiguous volumes: no placeholder for absent D, select E by
    // mouse in GUI and open with Enter. F6 on virtual root cannot write.
    state={}; state.mode={800,600,PIXEL_XRGB8888};
    browserLog.clear();
    browserMask=(uint32_t(1)<<2)|(uint32_t(1)<<4)|(uint32_t(1)<<25);
    browserAt=0; browserKeys={K_POINTER,K_ENTER,K_F5,K_F6,K_BACK,K_F6,K_F10};
    REQUIRE(manager_main(&api,state)==Action::Shutdown && browserAt==browserKeys.size());
    REQUIRE(copyCalls==1);
    REQUIRE(browserLog.find("DRIVE C: FAT32")!=std::string::npos &&
            browserLog.find("DRIVE E: exFAT")!=std::string::npos &&
            browserLog.find("DRIVE Z: exFAT")!=std::string::npos &&
            browserLog.find("DRIVE D:")==std::string::npos);
    REQUIRE(browserLog.find("OPEN E:\\")!=std::string::npos &&
            browserLog.find("BLOCKED Source and destination are the same file")!=std::string::npos);
    REQUIRE(std::strstr(cells[1],"3 drives") || std::strstr(cells[1],"3 drive"));

    // Real pixel-window event path: drag, maximize and restore, select E,
    // open/copy/paste using the toolbar and close the window. No CONIO paint.
    d.fill=[](int,int,int,int,unsigned){};
    d.text=[](int,int,unsigned,const char*){};
    d.console=[](const ConsoleView* view,int){REQUIRE(!view);};
    OsGdi graphics{OS_GDI_ABI,sizeof(OsGdi)};
    OsGui windows{OS_GUI_ABI,sizeof(OsGui)};
    REQUIRE(gdi_backend_main(&d,&graphics) && gui_backend_main(&graphics,browserEvent,&windows));
    api.gdi=&graphics; api.gui=&windows;
    api.conio=nullptr; api.tui=nullptr; // The pixel browser uses only the graphics tables.
    std::memset(cells,0,sizeof cells);
    state={}; state.mode={800,600,PIXEL_XRGB8888};
    browserAt=browserPointerAt=0; browserLog.clear(); browserKeys.clear(); browserPointers.clear();
    auto mouse=[&](int x,int y,unsigned pressed,unsigned buttons) {
        Pointer p{}; p.x=x;p.y=y;p.pressed=pressed;p.buttons=buttons;
        browserKeys.push_back(K_POINTER);browserPointers.push_back(p);
    };
    mouse(100,65,1,1); mouse(130,95,0,1); mouse(130,95,0,0);
    mouse(720,94,1,1); mouse(750,10,1,1);
    mouse(230,231,1,1); mouse(203,130,1,1); mouse(485,130,1,1);
    mouse(115,248,1,1); mouse(579,130,1,1); mouse(750,94,1,1);
    REQUIRE(manager_main(&api,state)==Action::Shell && browserAt==browserKeys.size());
    REQUIRE(browserPointerAt==browserPointers.size() && copyCalls==2);
    REQUIRE(!std::strcmp(copiedFrom.text(),"E:\\FILE.TXT") && !std::strcmp(copiedTo.text(),"C:\\FILE.TXT"));
    REQUIRE(browserLog.find("FILES GUI MOVED")!=std::string::npos &&
            browserLog.find("FILES GUI MAXIMIZED")!=std::string::npos &&
            browserLog.find("FILES GUI RESTORED")!=std::string::npos);
    REQUIRE(cells[0][0]==0);
    // Native GUI: double-click a drive and then a file in the resulting
    // listing, without using Enter or the Open toolbar button.
    state={};state.mode={800,600,PIXEL_XRGB8888};
    browserAt=browserPointerAt=0;browserLog.clear();browserKeys={K_F11};browserPointers.clear();
    mouse(220,132,1,1);mouse(220,132,0,0);
    mouse(220,132,1,1);mouse(220,132,0,0);
    mouse(220,132,1,1);mouse(220,132,0,0);
    mouse(220,132,1,1);
    REQUIRE(manager_main(&api,state)==Action::Edit && browserAt==browserKeys.size());
    REQUIRE(std::strcmp(state.browser.selected.text(),"C:\\FILE.TXT")==0);
    size_t first=browserLog.find("FILES DOUBLE CLICK");
    REQUIRE(first!=std::string::npos && browserLog.find("FILES DOUBLE CLICK",first+1)!=std::string::npos);
    browserPointers.clear();
}



void desktopTest() {
    // Only installed and registered user applications are shown by default;
    // even misplaced system components and tools must not enter the catalog.
    Display d{};
    d.screen=browserScreen;
    d.glyph=[](uint8_t,uint8_t)->uint8_t{return 0;};
    Services api{};
    api.abi=OS_MODULE_ABI; api.bytes=sizeof api; api.display=&d;
    api.event=browserEvent;
    OsConio conio{};
    const ConioHost host{OS_CONIO_ABI,sizeof(ConioHost),d.screen,d.glyph,browserEvent};
    REQUIRE(conio_main(&host,&conio) && conio_valid(&conio));
    api.conio=&conio;
    OsTui tui{OS_TUI_ABI,sizeof(OsTui)};
    REQUIRE(tui_main(&conio,&tui) && tui_valid(&tui));
    api.tui=&tui;
    api.log=[](const char* s){browserLog+=s;};
    api.fs.describe=message;
    TaskApi tasks{};
    tasks.startBackground=[](Id id){REQUIRE(id==Id::Worker); return true;};
    api.tasks=&tasks;
    api.fs.list=[](const Path& path,Visitor fn,void* ctx){
        Entry item{};
        auto add=[&](const char* name,bool directory=false){item={};std::strcpy(item.name,name);item.directory=directory;fn(ctx,item);};
        if(desktop::same(path.text(),desktop::Folder)){add("EDITOR.LNK");add("SETTINGS.LNK");add("Bad.LNK");add("notes.txt");add("Folder",true);}
        else {REQUIRE(desktop::same(path.text(),"C:\\OS\\TOOLS"));add("WORKER.APP");add("SYSCALL.APP");add("DESKTOP.APP");}
        return Error::ok;
    };
    api.fs.stat=[](const Path& p,Entry& e){
        e={};e.directory=desktop::same(p.text(),desktop::Folder)||desktop::same(p.name(),"Folder");
        return desktop::program(p)!=Id{} || desktop::same(p.text(),desktop::Folder) ||
            std::strstr(p.text(),"C:\\Desktop\\")?Error::ok:Error::notFound;
    };
    api.fs.read=[](const Path& p,void* out,size_t cap,size_t& n,FileSize){
        const char* data=desktop::same(p.name(),"EDITOR.LNK")?"OSLINK1\nC:\\OS\\APPS\\EDITOR.APP\n":
            desktop::same(p.name(),"SETTINGS.LNK")?"OSLINK1\nC:\\OS\\APPS\\SETTINGS.APP\n":"OSLINK1\nC:\\OS\\SYSTEM\\DESKTOP.APP\n";
        n=std::strlen(data);REQUIRE(n<cap);std::memcpy(out,data,n);return Error::ok;
    };
    Session state{};
    browserAt=0;browserLog.clear();browserKeys={K_F4,K_ENTER,K_DOWN,K_F4,K_F5,K_ENTER};
    REQUIRE(desktop_main(&api,state)==Action::Edit && browserAt==browserKeys.size());
    REQUIRE(browserLog.find("APP START EDITOR.APP")!=std::string::npos && browserLog.find("TOOL START WORKER.APP")!=std::string::npos);
    REQUIRE(browserLog.find("TOOL DESKTOP.APP")==std::string::npos && browserLog.find("DESKTOP ITEM Bad.LNK")!=std::string::npos);
    state.homeCursor=2;browserAt=0;browserLog.clear();browserKeys={K_ENTER,K_DOWN,K_ENTER};
    REQUIRE(desktop_main(&api,state)==Action::Edit && browserAt==browserKeys.size());
    REQUIRE(browserLog.find("DESKTOP BLOCKED Bad.LNK")!=std::string::npos && std::strcmp(state.browser.selected.text(),"C:\\Desktop\\notes.txt")==0);
    state.homeCursor=4;browserAt=0;browserKeys={K_ENTER};
    REQUIRE(desktop_main(&api,state)==Action::Files && desktop::same(state.browser.directory.text(),"C:\\DESKTOP\\Folder"));
    state.homeCursor=1;browserAt=0;browserKeys={K_F4,K_ESC,K_F4,K_DOWN,K_ENTER};
    REQUIRE(desktop_main(&api,state)==Action::Launch && state.launchModule==Id::Syscall && state.homeCursor==1);
}
