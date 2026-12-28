#include "apps/desktop.hpp"
#include "apps/desktop_scene.hpp"
#include "apps/double_click.hpp"
#ifndef OS_USER_DOCUMENT
#include <chrono>
#endif

namespace {
using namespace os::app;
using namespace os::app::desktop;
uint32_t clickTicks(){
#ifdef OS_USER_DOCUMENT
    return os::user::ticks();
#else
    using namespace std::chrono;
    return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()/10);
#endif
}

bool controls(const Services& api,VideoMode mode,unsigned accent,const Items& list){
    Layout l(mode);
    const Display& d=*api.display;
    itemLabels(d,l,accent,list);
    Bar bar{mode,list.cursor,accent,-1,-1};
    return api.panel(&api,bar)>=-1;
}
bool redraw(const Services& api,VideoMode mode,unsigned accent,const Items& list){
    Layout l(mode);scene(*api.display,l,accent,list);
    Bar bar{mode,list.cursor,accent,-1,-1};
    return api.panel(&api,bar)>=-1;
}
}
#ifdef OS_USER_DOCUMENT
#include "apps/document_api.hpp"
static os::app::Action systemMain(const os::app::Services* api,os::app::Session& session) {
#else
extern "C" os::app::Action app_main(const os::app::Services* api,os::app::Session& session) {
#endif
    using namespace os::app;
    using namespace os::app::desktop;
    if (!accepts(api) || !api->display || !api->panel || !session.mode.width) return Action::Rejected;
    const auto& d=*api->display;
    const auto mode=session.mode;
    Layout l(mode);
    const auto& prefs=session.prefs;
    Items items{};const unsigned page=pageSize(l);
    os::app::icons::scanGraphic(api->fs,items,page);
    if(!redraw(*api,mode,prefs.accent,items))return Action::Rejected;
    char name[32];
    describe(mode,name);
    api->log("SHELL "); api->log(name); api->log(" TASKBAR\r\n");
    bool moved=false;
    DoubleClick clicks;
    for (;;) {
        Pointer p{};
        int k=api->event(&p);
        if(k==K_POINTER)clicks.observe(p);else clicks.reset();
        if (k==K_ESC || k==K_F9) return Action::Text;
        if (k==K_F10) return Action::Shutdown;
        if (k==K_F8) return Action::Settings;
        if (k==K_F4) { session.launchModule=os::module::Id::Syscall; return Action::Launch; }
        if (k==K_F6 && d.count>1) {
            // F6 is a quick cycle through the established low-cost modes;
            // Settings exposes the complete hardware mode list.
            const unsigned quick=d.count<4?d.count:4;
            session.prefs.videoMode=prefs.videoMode>=quick?0:(prefs.videoMode+1)%quick;
            return Action::Shell;
        }
        if(k==K_F5){os::app::icons::scanGraphic(api->fs,items,page);if(!redraw(*api,mode,prefs.accent,items))return Action::Rejected;continue;}
        if(k==K_F7){
            os::Path p;os::Path::parse(Folder,p);Action next{};
            if(launchItem(api->fs,session,p,false,next)==os::Error::ok)return next;
            continue;
        }
        unsigned old=items.cursor,oldTop=items.top;
        if(items.count){
            if(k==K_LEFT || k==K_UP)items.cursor=(items.cursor+items.count-1)%items.count;
            if(k==K_RIGHT || k==K_DOWN || k==K_TAB)items.cursor=(items.cursor+1)%items.count;
            if(k==K_HOME)items.cursor=0;
            if(k==K_END)items.cursor=items.count-1;
            if(k==K_PAGEDOWN)items.cursor=items.cursor+page<items.count?items.cursor+page:items.count-1;
            if(k==K_PAGEUP)items.cursor=items.cursor>=page?items.cursor-page:0;
            items.top=(items.cursor/page)*page;
            if(items.top!=oldTop)os::app::icons::scanGraphic(api->fs,items,page);
        }
        if(k==K_POINTER && api->mouse){
            if(p.y>=l.barY){
                Bar bar{mode,0,prefs.accent,p.x,p.y};
                clicks.reset();
                if(p.pressed&1)api->panel(api,bar);
            } else if(p.pressed&1){
                bool hit=false;
                for(unsigned i=0;i<page && items.top+i<items.count;++i)if(itemRect(l,i).contains(p.x,p.y)){
                    hit=true;items.cursor=items.top+i;
                    if(clicks.press(items.cursor,p,clickTicks())){k=K_ENTER;api->log("DESKTOP DOUBLE CLICK\r\n");}
                    break;
                }
                if(!hit)clicks.reset();
            }
        }
        if(k==K_ENTER && items.count && items.error==os::Error::ok){
            const auto& item=items.rows[items.cursor-items.top];os::Path p;Action next{};
            auto rc=itemPath(item.name,p);
            if(rc==os::Error::ok)rc=launchItem(api->fs,session,p,false,next);
            if(rc==os::Error::ok)return next;
            api->log("DESKTOP BLOCKED ");api->log(item.name);api->log("\r\n");
            d.fill(8,l.barY-16,l.width-16,15,0x11213b);d.text(8,l.barY-14,0xffffff,"Cannot open item");
        }
        if(oldTop!=items.top){if(!redraw(*api,mode,prefs.accent,items))return Action::Rejected;}
        else if(old!=items.cursor && !controls(*api,mode,prefs.accent,items))return Action::Rejected;
        if (!moved && k==K_POINTER && (p.dx || p.dy)) {
            api->log("POINTER MOVED\r\n");
            moved=true;
        }
    }
}

#ifdef OS_USER_DOCUMENT
extern "C" void app_main(unsigned) {os::app::runSystem(systemMain,os::module::Id::Desktop);}
#endif
