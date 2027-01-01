#include "apps/power_api.hpp"
#include "apps/document_api.hpp"
#include "apps/settings_api.hpp"
#include "apps/desktop.hpp"
#include "apps/app_icons.hpp"
#include "apps/ui_theme.hpp"
#include "core/api_error.hpp"

namespace {
using namespace os;
using namespace os::app;
char* append(char* p,const char* s){while(*s)*p++=*s++;*p=0;return p;}
char* number(char* p,uint32_t v){if(v==power::Unknown)return append(p,"Unknown");p=desktop::number(p,v);*p=0;return p;}
struct Lines {
    char v[9][80]{};
    explicit Lines(const power::Status& s,bool valid){
        append(v[0],!valid?"Power API unavailable":s.flags&power::FixedTable?"ACPI fixed tables validated":"ACPI fixed tables unavailable");
        number(append(v[1],"RSDP revision: "),s.flags&power::Firmware?s.revision:power::Unknown);
        append(v[2],s.flags&power::Shutdown?"Shutdown: ACPI S5":"Shutdown: safe halt only");
        append(v[3],s.flags&power::Reset?"Restart: ACPI reset register":s.flags&power::LegacyReset?"Restart: legacy 8042":"Restart: unavailable");
        if(s.batteries)number(append(v[4],"Battery objects detected: "),s.batteries);else append(v[4],"Battery: none detected by static AML");
        auto p=number(append(v[5],"Capacity (remaining/full): "),s.remaining);p=number(append(p," / "),s.lastFull);
        if(s.unit<=1)append(p,s.unit?" mAh":" mWh");
        p=number(append(v[6],"Voltage: "),s.voltage);if(s.voltage!=power::Unknown)append(p," mV");
        append(v[7],s.acOnline==1?"AC adapter: online":s.acOnline==0?"AC adapter: offline":"AC adapter: unknown");
        append(v[8],"Sleep: not enabled (resume not implemented)");
    }
};
Action provider(const Services* api,Session& session){
    if(!acceptsText(api))return Action::Rejected;
    const bool gui=nativeWindow(*api,session,module::Id::PowerConfig);
    GuiWindow win{};GuiPlacement placement{};
    if(gui&&!api->gui->open(&win,&placement,session.mode,session.prefs.accent,"Power",540,370))return Action::Rejected;
    const unsigned active=settings::hostedIndex();const bool hosted=gui&&active!=user::Invalid;
    settings::Catalog sections{};if(hosted&&(!settings::load(sections)||active>=sections.count))return Action::Rejected;
    power::Status status{};bool valid=user::readPower(status)==user::Ok;
    unsigned confirm=0;const char* notice=nullptr;
    api->log("POWER SETTINGS READY\r\n");
    for(;;){
        const Lines lines(status,valid);
        GdiRect nav{},body{},off{},restart{};
        const bool canOff=valid&&(status.flags&power::Shutdown),canRestart=valid&&(status.flags&(power::Reset|power::LegacyReset));
        if(gui){
            const auto frame=win.frame;const auto& g=*api->gdi;
            nav={frame.x+1,frame.y+28,145,frame.h-29};
            body=hosted?GdiRect{frame.x+158,frame.y+41,frame.w-172,frame.h-55}:GdiRect{frame.x+14,frame.y+41,frame.w-28,frame.h-55};
            api->gui->begin(&win);
            if(theme::aurora())theme::panel(g.fill,body.x-9,body.y-10,body.w+17,body.h+17,theme::PanelBg);
            if(hosted){g.paint(nav,theme::SidebarBg);theme::vline(g.fill,nav.x+nav.w-1,nav.y,nav.h,theme::SidebarEdge);const unsigned slots=unsigned(nav.h>24?(nav.h-24)/35:1),first=active>=slots?active-slots+1:0;
                for(unsigned i=first;i<sections.count&&i<first+slots;++i){GdiRect r{nav.x+6,nav.y+10+int(i-first)*35,nav.w-13,30};
                    if(i==active){theme::navigation(g.fill,r.x,r.y,r.w,r.h);}
                    icons::application(g.fill,r.x+5,r.y+4,sections.rows[i].iconProgram,22);
                    g.caption(r.x+30,r.y+7,r.w-31,i==active?theme::SelectedText:theme::TextPrimary,sections.rows[i].name);
                }}
            if(!theme::aurora())theme::hline(g.fill,body.x,body.y,body.w,theme::HeaderLine);
            g.caption(body.x,body.y+9,body.w,0x20364a,"Power and firmware");
            for(int i=0;i<9&&body.y+32+i*21<body.y+body.h-75;++i)
                g.caption(body.x,body.y+32+i*21,body.w,0x20364a,lines.v[i]);
            const int bw=(body.w-6)/2;
            off={body.x,body.y+body.h-28,bw,24};restart={body.x+bw+6,off.y,bw,24};
            g.caption(body.x,off.y-40,body.w,0x55697a,notice?notice:confirm?"Save work first. Click again to confirm.":"Boot-time battery data; unknown if unavailable.");
            api->gui->button(off,confirm==power::PowerOff?"Confirm off":"Shut down F2",canOff);
            api->gui->button(restart,confirm==power::Restart?"Confirm restart":"Restart F3",canRestart);
            api->gui->present(&win);
        }else{
            auto field=api->conio->field;for(int y=0;y<25;++y)field(0,y,80,0x17,"");
            field(0,0,80,0x30,"  OS   /   POWER");
            for(int i=0;i<9;++i)field(2,3+i,76,0x17,lines.v[i]);
            field(2,20,76,0x1e,notice?notice:confirm?"Save work first. Press the same key again to confirm.":"Boot-time battery data; unknown if unavailable.");
            field(0,24,80,0x30," F2 Shutdown   F3 Restart   F5 Refresh   Esc Back");
        }
        Pointer p{};int key=gui?api->event(&p):api->conio->event(nullptr);
        if(gui){
            auto op=api->gui->input(&win,key,&p);
            if(op==GUI_CLOSE)return returnFromApp(session);
            if(hosted&&key==K_TAB&&settings::selectHosted((active+1)%sections.count))return returnFromApp(session);
            if(hosted&&key==K_F1){const auto* row=sections.find("Tasks");if(row&&settings::selectHosted(unsigned(row-sections.rows)))return returnFromApp(session);}
            if(op==GUI_HANDLED||op==GUI_MOVED||op==GUI_RESIZED||op==GUI_MAXIMIZED||op==GUI_RESTORED)continue;
            if(key==K_POINTER&&(p.pressed&1)){
                if(hosted&&nav.contains(p.x,p.y)){
                    const unsigned slots=unsigned(nav.h>24?(nav.h-24)/35:1),first=active>=slots?active-slots+1:0;
                    if(p.y>=nav.y+12){const unsigned i=first+unsigned(p.y-nav.y-12)/35;if(i<sections.count&&i!=active&&settings::selectHosted(i))return returnFromApp(session);}
                }else if(off.contains(p.x,p.y))key=K_F2;
                else if(restart.contains(p.x,p.y))key=K_F3;
            }
        }
        if(key==K_F10)return Action::Shutdown;
        if(key==K_ESC){if(confirm){confirm=0;notice=nullptr;}else return returnFromApp(session);}
        else if(key==K_F5){valid=user::readPower(status)==user::Ok;confirm=0;notice=nullptr;}
        else if(key==K_F2||key==K_F3){
            auto m=key==K_F2?power::PowerOff:power::Restart;
            if(!(m==power::PowerOff?canOff:canRestart)){notice="Requested transition is unavailable.";continue;}
            if(confirm!=m){confirm=m;notice=nullptr;continue;}
            const auto rc=user::requestPower(m);
            confirm=0;notice=rc==user::Busy?"Close other applications before shutting down.":user::apiError(rc);
        }
    }
}
}
extern "C" void app_main(unsigned){os::app::runSystem(provider,os::module::Id::PowerConfig);}
