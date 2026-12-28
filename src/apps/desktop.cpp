#include "apps/desktop_items.hpp"
#include "sdk/conio.h"

namespace {
using namespace os;
using namespace os::app;
using namespace os::app::desktop;
using module::Id;
constexpr unsigned Rows=16;
struct Catalog : Items {bool tools;};
Id identify(const char* name) {
#define OS_MODULE(value,symbol,filename,role,address,folder) if (same(name,filename)) return Id::symbol;
#include "core/modules.def"
#undef OS_MODULE
    return Id{};
}
const char* title(Id id) {
    switch(id) {
    case Id::Manager:return "File manager";
    case Id::Editor:return "Text editor";
    case Id::Settings:return "Settings";
    case Id::Worker:return "Background demo";
    case Id::Cpu:return "CPU demo";
    case Id::Probe:return "User mode test";
    case Id::Syscall:return "System call test";
    case Id::Ipc:return "IPC echo service";
    case Id::Window:return "Ring 3 window (Files F1)";
    case Id::FileInfo:return "File info (log output)";
    default:return "Shortcut";
    }
}
const char* status(const Item& i,bool tools){
    if(!tools)return i.directory?"Folder":i.link?(i.id==Id{}?"Broken link":"Shortcut"):"File";
    return i.id==Id::Window?"Graphics only":module::independentProgram(i.id)?"Independent":"Ready";
}
void line(const Services& api,const char* prefix,const char* name) {api.log(prefix);api.log(name);api.log("\r\n");}
void refresh(const Services& api,Catalog& c,bool report) {
    if(!c.tools){
        scan(api.fs,c,Rows);
        if(report && c.error==Error::ok)for(unsigned i=0;i<Rows && c.top+i<c.count;++i){
            const auto& a=c.rows[i];line(api,"DESKTOP ITEM ",a.name);
            if(a.id!=Id{})line(api,"APP ",module::filename(a.id));
        }
        return;
    }
    c.count=0;Path folder;Path::parse("C:\\OS\\Tools",folder);
    struct Scan {const Services* api;Catalog* c;bool report;} s{&api,&c,report};
    c.error=api.fs.list(folder,[](void* ctx,const Entry& item){
        auto& s=*static_cast<Scan*>(ctx);auto& c=*s.c;
        const auto id=identify(item.name);
        if(item.directory || module::location(id)!=module::Folder::TOOLS ||
           (!module::foregroundProgram(id) && !module::independentProgram(id)))return true;
        if(s.report)line(*s.api,"TOOL ",module::filename(id));
        if(c.count>=c.top && c.count-c.top<Rows){auto& a=c.rows[c.count-c.top];a={};memcpy(a.name,item.name,strlen(item.name)+1);a.id=id;}
        ++c.count;return true;
    },&s);
    const unsigned old=c.top;api.tui->navigate(&c,4,Rows,0,nullptr);
    if(c.error==Error::ok && c.top!=old)refresh(api,c,false);
}
void draw(const Services& api,const Catalog& c,const char* notice){
    auto screen=api.conio->field;
    window(1,1,80,25);textattr(0x17);clrscr();
    screen(0,0,80,0x07,c.tools?"  OS   /   TOOLS                                               TEXT MODE":"  OS   /   DESKTOP                                             TEXT MODE");
    screen(0,1,80,0x30,c.tools?"  Developer tools   C:\\OS\\Tools":"  Desktop folder    C:\\Desktop");
    screen(2,3,76,0x1b,"Name                          Description                 Type / Status");
    if(c.error!=Error::ok)screen(2,5,76,0x1e,api.fs.describe(c.error));
    else if(!c.count)screen(2,5,76,0x1e,"Empty desktop - F7 opens folder");
    else for(unsigned i=0;i<Rows && c.top+i<c.count;++i){
        const auto& a=c.rows[i];const int y=4+int(i);const unsigned color=api.tui->listRow(y,c.top+i==c.cursor);
        api.tui->label(2,y,28,color,a.name);
        screen(32,y,26,color,a.id!=Id{}?title(a.id):"");
        screen(60,y,19,color,status(a,c.tools));
    }
    if(c.count>Rows){screen(2,20,44,0x1b,"PgUp/PgDn Page    Home/End First/Last");api.tui->progress(48,20,30,c.cursor+1,c.count);}
    screen(0,22,80,0x0e,notice);
    screen(0,24,80,0x30,c.tools?" Up/Down Enter Open F4 Desktop F5 Refresh F7 Folder F9 Graphics F10 Off":" Up/Down Enter Open F4 Tools F5 Refresh F7 Folder F9 Graphics F10 Off");
}
}
#ifdef OS_USER_DOCUMENT
#include "apps/document_api.hpp"
static os::app::Action systemMain(const os::app::Services* api,os::app::Session& session) {
#else
extern "C" os::app::Action app_main(const os::app::Services* api,os::app::Session& session) {
#endif
    using namespace os;using namespace os::app;using namespace os::app::desktop;
    if(!acceptsText(api)||!conio_bind(api->conio)||session.mode.width||!api->fs.list)return Action::Rejected;
    Catalog c{};unsigned toolsCursor=0;c.cursor=session.homeCursor;c.top=c.cursor/Rows*Rows;
    refresh(*api,c,true);
    const char* notice=session.notice?session.notice:"Select an item";
    draw(*api,c,notice);api->log("DESKTOP READY\r\n");
    for(;;){
        const int k=api->conio->event(nullptr);
        if(k==K_F10)return Action::Shutdown;
        if(k==K_F9){if(!c.tools)session.homeCursor=c.cursor;return Action::Shell;}
        if(k==K_F7){Path p;Path::parse(Folder,p);Action a{};const auto e=launchItem(api->fs,session,p,true,a);if(e==Error::ok)return a;notice=api->fs.describe(e);}
        if(k==K_F4 || (k==K_ESC && c.tools)){
            if(c.tools)toolsCursor=c.cursor;else session.homeCursor=c.cursor;
            c.tools=!c.tools;c.cursor=c.tools?toolsCursor:session.homeCursor;c.top=c.cursor/Rows*Rows;
            refresh(*api,c,true);notice=c.tools?"Select a developer tool (Esc returns to desktop)":"Select an item";
            draw(*api,c,notice);api->log(c.tools?"TOOLS READY\r\n":"APPLICATIONS READY\r\n");continue;
        }
        if(k==K_F5){refresh(*api,c,true);notice="Folder refreshed";}
        if(c.error==Error::ok && c.count){
            const unsigned old=c.top;const bool moved=api->tui->navigate(&c,4,Rows,k,nullptr)!=0;
            if(c.top!=old)refresh(*api,c,false);
            if(c.error==Error::ok && c.count){
                const auto& a=c.rows[c.cursor-c.top];
                if(moved)line(*api,c.tools?"TOOL SELECT ":a.id!=Id{}?"APP SELECT ":"ITEM SELECT ",a.id!=Id{}?module::filename(a.id):a.name);
                if(k==K_ENTER){
                    if(c.tools){
                        if(a.id==Id::Window)notice="Use F9, open Files and press F1.";
                        else if(module::independentProgram(a.id)){
                            const bool started=api->tasks && api->tasks->startBackground && api->tasks->startBackground(a.id);
                            if(started)line(*api,"TOOL START ",module::filename(a.id));
                            notice=started?"Independent application started.":"Cannot start independent application.";
                        } else {session.launchModule=a.id;line(*api,"TOOL START ",module::filename(a.id));return Action::Launch;}
                    } else {
                        Path p;Action next{};auto e=itemPath(a.name,p);
                        if(e==Error::ok)e=launchItem(api->fs,session,p,true,next);
                        if(e==Error::ok){session.homeCursor=c.cursor;line(*api,a.id!=Id{}?"APP START ":"ITEM OPEN ",a.id!=Id{}?module::filename(a.id):a.name);return next;}
                        notice=api->fs.describe(e);line(*api,"DESKTOP BLOCKED ",a.name);
                    }
                }
            }
        }
        if(!c.tools)session.homeCursor=c.cursor;
        draw(*api,c,notice);
    }
}
#ifdef OS_USER_DOCUMENT
extern "C" void app_main(unsigned){os::app::runSystem(systemMain,os::module::Id::Home);}
#endif
