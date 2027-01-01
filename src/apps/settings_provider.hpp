#include "apps/desktop.hpp"
#include "core/smp.hpp"
#include "apps/display_modes.hpp"
#include "apps/app_icons.hpp"
#include "apps/task_table_layout.hpp"
#include "apps/task_monitor.hpp"
#include "apps/task_presentation.hpp"
#include "apps/settings_units.hpp"
#include "apps/ui_theme.hpp"
#include <string.h>
#ifdef OS_USER_DOCUMENT
#include "apps/document_api.hpp"
#include "apps/settings_api.hpp"
#endif

namespace {
using namespace os::app;
void saveNow(Session& session) {
#ifdef OS_USER_DOCUMENT
    if(!commitSystemPreferences())session.prefsSaveFailed=true;
#else
    (void)session; // supervisor stores on return in the host/legacy path
#endif
}
const char* themeName(unsigned id) {return id?"Aurora":"Dusk";}
const char* profileName(unsigned id) {return id?"Enhanced":"Basic";}
struct UiProfile {
    unsigned bits;
    UiProfile():bits(os::user::invoke(os::user::Call::UiProfile)){}
    bool valid() const {
        using namespace os::user;
        return !(bits&~(UiBootEnhanced|UiNextEnhanced|UiRendering|UiFailed));
    }
    bool boot() const {return valid() && (bits&os::user::UiBootEnhanced);}
    bool next() const {return valid() && (bits&os::user::UiNextEnhanced);}
    bool failed() const {return valid() && (bits&os::user::UiFailed);}
    bool rendering() const {return valid() && !failed() && (bits&os::user::UiRendering);}
};
void chooseProfile(const Services& api,Session& session,unsigned id) {
    const UiProfile profile;
    if(!profile.valid() || (id==profile.next() && !session.prefsSaveFailed))return;
    // Re-read the kernel's saved choice after each request. A failed write
    // must not leave an optimistic check mark or success in the serial log.
    session.prefsSaveFailed=os::user::invoke(os::user::Call::UiSelect,id)!=os::user::Ok;
    if(session.prefsSaveFailed)api.log("UI PROFILE SAVE FAILED\r\n");
    else api.log(id?"UI NEXT ENHANCED\r\n":"UI NEXT BASIC\r\n");
}
void chooseTheme(const Services& api,Session& session,bool startup,unsigned id) {
    if((startup?session.prefs.startupTheme:session.prefs.theme)==id)return;
#ifdef OS_USER_DOCUMENT
    const auto rc=os::user::invoke(os::user::Call::ThemeSelect,id|(startup?os::user::ThemeStartup:0));
    session.prefsSaveFailed=rc!=os::user::Ok;
    if(rc!=os::user::Ok && rc!=os::user::Unavailable)return;
#endif
    if(startup)session.prefs.startupTheme=id;
    else {session.prefs.theme=id;theme::select(id);}
    if(startup)api.log(id?"THEME STARTUP AURORA\r\n":"THEME STARTUP DUSK\r\n");
    else api.log(id?"THEME NOW AURORA\r\n":"THEME NOW DUSK\r\n");
}
bool themeKey(const Services& api,Session& session,int key) {
    if(key!='6' && key!='7')return false;
    const bool startup=key=='7';
    chooseTheme(api,session,startup,1-(startup?session.prefs.startupTheme:session.prefs.theme));
    return true;
}
int showTasks(const Services& api,bool mouse) {
    using namespace settings;
    auto screen=api.conio->field;TaskMonitor m;
    if(api.tasks->monitor)api.tasks->monitor(true);
    auto number=[screen](int x,int y,int w,unsigned color,uint32_t value) {
        char text[12];*desktop::number(text,value)=0;screen(x,y,w,color,text);
    };
    constexpr unsigned per=17;
    bool first=true;
    for (;;) {
        m.refresh(*api.tasks);m.keepVisible(per);
        for(int y=0;y<25;++y)screen(0,y,80,0x17,"");
        screen(0,0,80,0x30,"  OS   /   TASK MANAGER                              Esc Close");
        char cpu[12],ram[48];totalsText(m,cpu,ram);
        screen(2,1,8,0x1f,"CPU");screen(6,1,8,0x1e,m.valid?cpu:"--");
        screen(20,1,5,0x1f,"RAM");screen(25,1,50,0x1e,ram);
        char cores[96];cpuText(m,cores);screen(2,3,76,0x1e,cores);
        const char* filters[]={"Applications","System","All"};
        for(unsigned i=0;i<3;++i)screen(2+int(i)*16,2,15,m.filter==i?0x30:0x1f,filters[i]);
        screen(2,4,76,0x1f,"");
        screen(2,4,10,0x1f,"ID");screen(13,4,14,0x1f,"Application");
        screen(28,4,15,0x1f,"State");screen(46,4,5,0x1f,"CPU");
        screen(52,4,11,0x1f,"RAM MiB");screen(64,4,4,0x1f,"Ring");
        for(unsigned i=m.top;i<m.count && i<m.top+per;++i) {
            const auto& r=m.rows[i];const auto& t=r.info;const int y=5+int(i-m.top);
            const unsigned color=t.id==m.selected?0x30:0x17;
            screen(2,y,76,color,"");number(2,y,10,color,t.id);
            char appName[112];processPresentation(t,appName);screen(13,y,14,color,appName);screen(28,y,15,color,stateName(t.state));
            char value[12];percentText(value,r.cpu);screen(46,y,5,color,m.valid?value:"--");
            char mem[12];*settings::mib(mem,t.ramKiB)=0;screen(52,y,11,color,mem);screen(64,y,4,color,t.privilege==3?"3":"0");
            if(t.flags&TaskEnding)screen(69,y,8,color,"Ending");
        }
        screen(2,22,76,0x1b,m.notice?m.notice:m.canEnd()?"Mapped RAM includes shared pages.":"Protected process / mapped RAM includes shared pages.");
        screen(0,24,80,0x30,m.confirm?" Enter Confirm end    Esc Cancel":" Up/Down Select   Del End task   Tab Filter   F5 Refresh   Esc Back");
        if(first){api.log("TASK LIST READY\r\n");first=false;}
        Pointer p{};const int key=api.conio->event(mouse?&p:nullptr);
        if(key==K_TASK_REFRESH){api.log("TASK STATS REFRESH\r\n");continue;}
        if(key==K_ESC && m.confirm){m.confirm=0;m.notice=nullptr;continue;}
        if(key==K_ESC || key==K_F1 || key==K_F10) {
            if(api.tasks->monitor)api.tasks->monitor(false);return key;
        }
        if(key==K_TAB)m.changeFilter((m.filter+1)%3);
        else if(key==K_F6)m.nextCpuPage();
        else if(key==K_DELETE || (key==K_ENTER && m.confirm))m.end(*api.tasks);
        else if(key==K_POINTER && (p.pressed&1)) {
            if(p.row==2 && p.column>=2 && p.column<50)m.changeFilter(unsigned(p.column-2)/16);
            else if(p.row>=5 && p.row<22)m.select(m.top+unsigned(p.row-5));
        } else if(key==K_F5)api.log("TASK LIST READY\r\n");
        else if(key==K_UP || key==K_DOWN || key==K_HOME || key==K_END || key==K_PAGEUP || key==K_PAGEDOWN)m.move(key,per);
    }
}
// Settings is one application with two frontends. The graphical frontend
// owns an ordinary client surface; it never paints the desktop or changes
// video hardware itself.
enum Section { DisplayPage, MousePage, KeyboardPage, SystemPage, OtherPage, TaskPage };
struct SettingsLayout {
    GdiRect nav,body,ratio,prev,next,apply;
    int listY,rows;
    explicit SettingsLayout(const GuiWindow& win,bool hosted=false) {
        const auto r=win.frame;
        nav=hosted?GdiRect{r.x+1,r.y+28,145,r.h-29}:GdiRect{};
        body=hosted?GdiRect{r.x+158,r.y+41,r.w-172,r.h-55}:GdiRect{r.x+14,r.y+41,r.w-28,r.h-55};
        ratio={body.x,body.y+48,body.w,26};
        listY=body.y+82;
        rows=(body.h-148)/22;if(rows<1)rows=1;
        prev={body.x,body.y+body.h-54,64,23};
        next={prev.x+70,prev.y,64,23};
        apply={body.x+body.w-102,prev.y,102,23};
    }
    GdiRect category(int i) const {return {nav.x+7,nav.y+12+i*35,nav.w-14,30};}
    GdiRect row(int i) const {return {body.x,listY+i*22,body.w,22};}
    GdiRect control(int n) const {return {body.x,body.y+60+n*42,body.w,30};}
    GdiRect choice(int row,unsigned id) const {
        const auto r=control(row+3);
        const int left=18*GUI_FONT_W;
        const int width=(r.w-left-6)/2;
        return {r.x+left+int(id)*(width+6),r.y,width,r.h};
    }
};

Action graphicalSettings(const Services& api,Session& session) {
    using namespace os::app::settings;
    GuiWindow win{};GuiPlacement placement{};
    if(!api.gui->open(&win,&placement,session.mode,session.prefs.accent,os::module::settingsTitle(PROVIDER_ID),540,370))return Action::Rejected;
    const auto& g=*api.gdi;const auto& d=*api.display;
    auto& prefs=session.prefs;
    constexpr Section section=PROVIDER_PAGE;
    const unsigned active=hostedIndex();
    const bool hosted=active!=os::user::Invalid;
    Catalog catalog{};
    if(hosted && (!load(catalog) || active>=catalog.count))return Action::Rejected;
    auto switchTo=[&](const char* key){const auto* r=catalog.find(key);return r && selectHosted(unsigned(r-catalog.rows));};
    Ratio filter=All;
    TaskMonitor taskMonitor;
    unsigned selected=prefs.videoMode,top=0,indices[DISPLAY_MODE_CAPACITY]{},count=0;
    bool playing=false;const char* notice=nullptr;
    const char* const pages[]={"Display","Mouse","Keyboard","System info","Other","Tasks"};
    auto text=[&](int x,int y,int w,const char* s,unsigned color=0x20364a){g.caption(x,y,w,color,s);};
    auto button=[&](GdiRect r,const char* s,bool enabled=true){api.gui->button(r,s,enabled);};
    auto metric=[&](int x,int y,int w,const char* title,uint32_t value) {
        char number[12];*desktop::number(number,value)=0;
        text(x,y,w-90,title);text(x+w-90,y,90,number,0x195774);
    };
    auto ramMetric=[&](int x,int y,int w,const char* title,uint32_t value) {
        char number[12];*settings::mib(number,value)=0;
        text(x,y,w-90,title);text(x+w-90,y,90,number,0x195774);
    };
    if(section==TaskPage && api.tasks && api.tasks->monitor)api.tasks->monitor(true);
    auto rebuild=[&]() {
        count=matches(d.modes,d.count,filter,indices);
        bool present=false;for(unsigned i=0;i<count;++i)if(indices[i]==selected)present=true;
        if(!present && count)selected=indices[0];
        top=0;
    };
    rebuild();
    auto draw=[&]() {
        const SettingsLayout l(win,hosted);const auto b=l.body;
        api.gui->begin(&win);
        if(theme::aurora())theme::panel(g.fill,b.x-9,b.y-10,b.w+17,b.h+17,theme::PanelBg);
        if(hosted){
            const unsigned per=unsigned(l.nav.h>24?(l.nav.h-24)/35:1);
            const unsigned first=active>=per?active-per+1:0;
            g.paint(l.nav,theme::SidebarBg);
            theme::vline(g.fill,l.nav.x+l.nav.w-1,l.nav.y,l.nav.h,theme::SidebarEdge);
            for(unsigned i=first;i<catalog.count && i<first+per;++i){
                const auto r=l.category(int(i-first));
                if(i==active){
                    theme::navigation(g.fill,r.x,r.y,r.w,r.h);
                }
                icons::application(g.fill,r.x+5,r.y+4,catalog.rows[i].iconProgram,22);
                text(r.x+30,r.y+7,r.w-31,catalog.rows[i].name,i==active?theme::SelectedText:theme::TextPrimary);
            }
        }
        if(!theme::aurora())theme::hline(g.fill,b.x,b.y,b.w,theme::HeaderLine);
        text(b.x,b.y+14,b.w,pages[section],0x163b50);
        if(section==DisplayPage) {
            char current[32];desktop::describe(session.mode,current);
            text(b.x,b.y+31,b.w/2,"Active resolution");
            text(b.x+b.w/2,b.y+31,b.w/2,current);
            const int step=l.ratio.w/int(RatioCount);
            for(unsigned i=0;i<RatioCount;++i){
                GdiRect r{l.ratio.x+int(i)*step,l.ratio.y,step-2,l.ratio.h};
                g.paint(r,i==filter?0x327da7:0xdfe9f2);
                text(r.x+5,r.y+8,r.w-7,i?ratioName(Ratio(i)):"All",i==filter?0xffffff:0x20364a);
            }
            unsigned cursor=0;
            for(unsigned i=0;i<count;++i)if(indices[i]==selected)cursor=i;
            if(cursor<top)top=cursor;
            if(cursor>=top+unsigned(l.rows))top=cursor-unsigned(l.rows)+1;
            for(int row=0;row<l.rows && top+unsigned(row)<count;++row) {
                auto r=l.row(row);unsigned index=indices[top+row];
                g.paint(r,index==selected?0xb9dbe9:row%2?0xf0f4f7:0xffffff);
                if(index==selected)g.fill(r.x,r.y,3,r.h,0x327da7);
                char name[32];desktop::describe(d.modes[index],name);
                text(r.x+10,r.y+6,r.w/2,name);
                text(r.x+r.w/2,r.y+6,r.w/3,ratioName(ratio(d.modes[index])));
                if(index==prefs.videoMode)text(r.x+r.w-64,r.y+4,60,"Chosen");
            }
            button(l.prev,"Prev",top>0);button(l.next,"Next",top+unsigned(l.rows)<count);
            button(l.apply,"Apply",count!=0 && selected!=prefs.videoMode);
            text(b.x,b.y+b.h-24,b.w,session.prefsSaveFailed?"Settings not saved - check system disk.":notice?notice:"Apply when all windows are closed.",0x455c70);
        } else if(section==MousePage) {
            text(b.x,b.y+36,b.w,api.mouse?"PS/2 mouse detected":"No mouse detected");
            button(l.control(0),prefs.pointerSpeed==1?"Pointer speed: 1x   Change":"Pointer speed: 2x   Change",api.mouse);
            text(b.x,b.y+110,b.w,session.prefsSaveFailed?"Settings not saved - check system disk.":"Changes take effect immediately.");
        } else if(section==KeyboardPage) {
            text(b.x,b.y+40,b.w,"Keyboard layout: English (US)");
            text(b.x,b.y+65,b.w,"PS/2 keyboard");
            if(api.interruptStats){InterruptStats s{};api.interruptStats(&s);metric(b.x,b.y+92,b.w,"Keyboard interrupts",s.keyboard);}
            button(l.control(2),"Refresh statistics");
            text(b.x,b.y+166,b.w,"Additional layouts are not installed.",0x455c70);
        } else if(section==SystemPage) {
            text(b.x,b.y+36,b.w,"OS / x86 32-bit / protected mode");
#ifdef OS_USER_DOCUMENT
            char cpuLine[64]="Ring 3 | CPUs online: ";
            os::smp::Info cpu{};if(os::user::invoke(os::user::Call::SmpInfo,os::user::address(&cpu))==os::user::Ok){auto* q=desktop::number(cpuLine+22,cpu.online);*q++='/';*desktop::number(q,cpu.detected)=0;text(b.x,b.y+53,b.w,cpuLine);}else
#endif
            text(b.x,b.y+53,b.w,"Applications: Ring 3");
            if(api.memory && api.memory->stats) {
                MemoryStats ram{};api.memory->stats(&ram);
                ramMetric(b.x,b.y+72,b.w,"Managed RAM (MiB)",ram.totalKiB);
                ramMetric(b.x,b.y+89,b.w,"Used RAM (MiB)",ram.totalKiB-ram.freeKiB);
                ramMetric(b.x,b.y+106,b.w,"Free RAM (MiB)",ram.freeKiB);
                ramMetric(b.x,b.y+123,b.w,"Peak RAM (MiB)",ram.peakKiB);
                ramMetric(b.x,b.y+140,b.w,"Largest free (MiB)",ram.largestKiB);
#ifdef OS_USER_DOCUMENT
                MemoryDetails detail{};
                if(os::user::memoryDetails(detail)){
                    ramMetric(b.x,b.y+157,b.w,"Shared RAM (MiB)",detail.ownerPages[6]*4);
                    ramMetric(b.x,b.y+174,b.w,"Metadata (MiB)",detail.reservedPages*4);
                    metric(b.x,b.y+191,b.w,"Free extents",detail.freeExtents);
                    metric(b.x,b.y+208,b.w,"Physical extents",ram.blocks);
                }
#endif
            }
            if(b.h>288 && api.interruptStats){InterruptStats s{};api.interruptStats(&s);metric(b.x,b.y+270,b.w,"Timer ticks",s.ticks);}
            button(l.control(4),"Task manager (F1)");
        } else if(section==OtherPage) {
            const UiProfile profile;
            text(b.x+111,b.y+14,b.w-111,!api.link?"Ethernet: no adapter":api.link()?"Ethernet: link up":"Ethernet: link down",theme::TextMuted);
            text(b.x,b.y+36,18*GUI_FONT_W,profile.boot()?"Session: Enhanced":"Session: Basic",theme::TextPrimary);
            text(b.x+18*GUI_FONT_W,b.y+36,b.w-18*GUI_FONT_W,
                 !profile.valid()?"Profile unavailable":profile.failed()?"Basic (fallback)":profile.rendering()?"Renderer: Enhanced":"Renderer: Basic",
                 profile.failed()?theme::PillErrText:theme::TextPrimary);
            button(l.control(0),prefs.accent==0?"Accent color: Mint":prefs.accent==1?"Accent color: Blue":"Accent color: Amber");
            button(l.control(1),playing?"PC speaker: stop test":"PC speaker: test 440 Hz",api.tone!=nullptr);
            button(l.control(2),prefs.startupGraphics?"Startup: Graphical desktop":"Startup: Text desktop");
            const char* labels[]={"Current theme [6]","Startup theme [7]","UI on restart [8]"};
            for(int row=0;row<3;++row){
                const auto first=l.choice(row,0);
                const int ty=first.y+(first.h-GUI_FONT_H)/2;
                text(b.x,ty,first.x-b.x,labels[row],theme::TextPrimary);
                for(unsigned id=0;id<2;++id){
                    const auto r=l.choice(row,id);
                    const char* name=row==2?profileName(id):themeName(id);
                    const bool chosen=row==2?(profile.valid() && profile.next()==id):(row?prefs.startupTheme:prefs.theme)==id;
                    if(chosen)theme::pillBox(g.fill,r.x,r.y,r.w,r.h,theme::SelectedNavBg,theme::SelectedNavBorder);
                    else theme::buttonBox(g.fill,r.x,r.y,r.w,r.h,row!=2 || profile.valid());
                    const int tx=r.x+(r.w-int(strlen(name))*GUI_FONT_W)/2;
                    text(tx,ty,r.x+r.w-tx,name,chosen?theme::SelectedText:theme::TextPrimary);
                }
            }
            if(session.prefsSaveFailed)
                text(b.x,b.y+(b.h<330?301:310),b.w,"Settings not saved - check system disk.",theme::PillErrText);
        } else if(api.tasks) {
            auto& m=taskMonitor;m.refresh(*api.tasks);
            const TaskColumns c(b);m.keepVisible(c.per);
            char cpu[12],ram[48];totalsText(m,cpu,ram);
            text(b.x,b.y+32,46,"CPU");text(b.x+46,b.y+32,55,m.valid?cpu:"--",0x195774);
            char cores[96];cpuText(m,cores);text(b.x+66,b.y+14,b.w-66,cores,0x195774);
            text(b.x+110,b.y+32,36,"RAM");text(b.x+148,b.y+32,b.w-148,ram,0x195774);
            const int cw=100,rw=b.w-110;
            g.fill(b.x,b.y+51,cw,5,0xcbd9e6);g.fill(b.x,b.y+51,int(m.overallCpu)*cw/100,5,0x327da7);
            g.fill(b.x+110,b.y+51,rw,5,0xcbd9e6);g.fill(b.x+110,b.y+51,int(m.ramPercent())*rw/100,5,0x327da7);
            const char* filters[]={"Applications","System","All"};
            for(unsigned i=0;i<3;++i) {
                const GdiRect r{b.x+int(i)*b.w/3,b.y+65,b.w/3-3,25};
                g.paint(r,i==m.filter?0xbddce9:0xdfe9f2);
                text(r.x+5,r.y+6,r.w-9,filters[i]);
                if(i==m.filter)g.fill(r.x,r.y,3,r.h,desktop::color(prefs.accent));
            }
            g.fill(b.x,c.headerY,b.w,22,0xcbd9e6);
            auto cell=[&](GdiRect col,int y,const char* value){if(col.w>0)text(col.x,y,col.w,value);};
            const int hy=c.headerY+(22-GUI_FONT_H)/2;
            cell(c.id,hy,"ID");cell(c.name,hy,"Application");cell(c.state,hy,"State");
            cell(c.cpu,hy,"CPU");cell(c.ram,hy,"RAM MiB");cell(c.ring,hy,"Ring");
            for(unsigned i=m.top;i<m.count && i<m.top+c.per;++i) {
                const auto& row=m.rows[i];const auto& t=row.info;
                const int y0=c.firstY+int(i-m.top)*TaskColumns::RowHeight;
                const int y=y0+(TaskColumns::RowHeight-GUI_FONT_H)/2;char id[12],mem[12],use[12];
                *desktop::number(id,t.id)=0;*settings::mib(mem,t.ramKiB)=0;percentText(use,row.cpu);
                g.fill(b.x,y0,b.w,TaskColumns::RowHeight,t.id==m.selected?0xbddce9:i%2?0xe9eff4:0xffffff);
                if(t.id==m.selected)g.fill(b.x,y0,3,TaskColumns::RowHeight,0x327da7);
                char appName[112];icons::application(g.fill,c.iconX,y0+2,processPresentation(t,appName),TaskColumns::IconSize);
                cell(c.id,y,id);cell(c.name,y,appName);
                cell(c.state,y,t.flags&TaskEnding?"Ending":c.state.w<135?compactState(t.state):stateName(t.state));
                cell(c.cpu,y,m.valid?use:"--");cell(c.ram,y,mem);cell(c.ring,y,t.privilege==3?"3":"0");
            }
            const GdiRect end{b.x,b.y+b.h-54,155,23};
            button(end,m.confirm?"Confirm end":"End task (Del)",m.canEnd());
            text(b.x+163,end.y+4,b.w-163,"PgUp/PgDn  F5",0x455c70);
            text(b.x,b.y+b.h-24,b.w,m.notice?m.notice:m.canEnd()?"Mapped RAM includes shared pages.":"Protected process / mapped RAM includes shared pages.",0x455c70);
        }
        api.gui->present(&win);
    };
    draw();api.log("SETTINGS PROVIDER GUI READY\r\n");if(section==TaskPage)api.log("TASK LIST READY\r\n");
    auto accent=[&](){prefs.accent=(prefs.accent+1)%3;saveNow(session);api.log("ACCENT CHANGED\r\n");};
    auto speed=[&](){if(api.mouse){prefs.pointerSpeed=3-prefs.pointerSpeed;saveNow(session);}};
    auto startup=[&](){prefs.startupGraphics=1-prefs.startupGraphics;saveNow(session);api.log(prefs.startupGraphics?"STARTUP GRAPHICS\r\n":"STARTUP TEXT\r\n");};
    auto speaker=[&](){if(api.tone){playing=!playing;api.tone(playing?440:0);}};
    auto mode=[&](unsigned index){if(index<d.count && index!=prefs.videoMode){prefs.videoMode=index;saveNow(session);api.log("DISPLAY CHANGED\r\n");}};
    for(;;) {
        Pointer p{};int key=api.event(&p);
        if(key==K_TASK_REFRESH){if(section==TaskPage){draw();api.log("TASK STATS REFRESH\r\n");}continue;}
        int op=api.gui->input(&win,key,&p);
        if(op==GUI_CLOSE)return returnFromApp(session);
        if(op==GUI_HANDLED)continue;
        if(op==GUI_MOVED){if(!win.cached)draw();continue;}
        if(op==GUI_RESIZED || op==GUI_MAXIMIZED || op==GUI_RESTORED || key==K_WINDOW_REFRESH){draw();continue;}
        if(key==K_F10)return Action::Shutdown;
        if(key==K_ESC){if(section==TaskPage && taskMonitor.confirm){taskMonitor.confirm=0;taskMonitor.notice=nullptr;draw();continue;}return returnFromApp(session);}
        if(key==K_F1 && hosted){if(active!=unsigned(catalog.find("Tasks")?catalog.find("Tasks")-catalog.rows:active) && switchTo("Tasks"))return returnFromApp(session);continue;}
        if(key==K_F1 && section==SystemPage){settings::SettingsOpen("Tasks");continue;}
        if(hosted && key==K_TAB && catalog.count){if(selectHosted((active+1)%catalog.count))return returnFromApp(session);}
        // Retain the familiar text Settings keyboard shortcuts.
        if(section==OtherPage && key=='1'){accent();draw();continue;}
        if(section==MousePage && key=='2'){speed();draw();continue;}
        if(section==OtherPage && key=='3'){speaker();draw();continue;}
        if(section==OtherPage && key=='5'){startup();draw();continue;}
        if(section==OtherPage && key=='8'){chooseProfile(api,session,!UiProfile{}.next());draw();continue;}
        if(section==OtherPage && themeKey(api,session,key)){draw();continue;}
        if(section==DisplayPage && key=='4' && d.count){mode((prefs.videoMode+1)%d.count);selected=prefs.videoMode;filter=All;rebuild();draw();continue;}
        const SettingsLayout l(win,hosted);const auto b=l.body;
        const bool click=key==K_POINTER && (p.pressed&1);
        if(hosted && click && l.nav.contains(p.x,p.y)){
            const unsigned per=unsigned(l.nav.h>24?(l.nav.h-24)/35:1),first=active>=per?active-per+1:0;
            for(unsigned i=first;i<catalog.count && i<first+per;++i)if(l.category(int(i-first)).contains(p.x,p.y)){
                if(i!=active && selectHosted(i))return returnFromApp(session);break;
            }
            continue;
        }
        if(section==DisplayPage) {
            if(key==K_LEFT || key==K_RIGHT || (click && l.ratio.contains(p.x,p.y))) {
                if(click) {
                    unsigned i=unsigned((p.x-l.ratio.x)/(l.ratio.w/int(RatioCount)));
                    if(i>=RatioCount)continue;
                    filter=Ratio(i);
                } else filter=Ratio((unsigned(filter)+(key==K_LEFT?RatioCount-1:1))%RatioCount);
                rebuild();draw();continue;
            }
            if(!count)continue;
            unsigned cursor=0;for(unsigned i=0;i<count;++i)if(indices[i]==selected)cursor=i;
            if(key==K_UP && cursor)--cursor;
            else if(key==K_DOWN && cursor+1<count)++cursor;
            else if(key==K_HOME)cursor=0;
            else if(key==K_END)cursor=count-1;
            else if(key==K_PAGEUP || (click && l.prev.contains(p.x,p.y)))cursor=cursor>unsigned(l.rows)?cursor-l.rows:0;
            else if(key==K_PAGEDOWN || (click && l.next.contains(p.x,p.y)))cursor=cursor+unsigned(l.rows)<count?cursor+l.rows:count-1;
            else if(key==K_ENTER || (click && l.apply.contains(p.x,p.y))) {
                if(selected!=prefs.videoMode){
                    mode(selected);
                    if(session.prefsSaveFailed){draw();continue;}
                    return returnFromApp(session); // supervisor changes mode after the last client exits
                }
                continue;
            } else if(click) {
                bool hit=false;for(int i=0;i<l.rows && top+unsigned(i)<count;++i)if(l.row(i).contains(p.x,p.y)){cursor=top+i;hit=true;break;}
                if(!hit)continue;
            } else continue;
            selected=indices[cursor];draw();
        } else if(section==MousePage && (key==K_ENTER || (click && l.control(0).contains(p.x,p.y)))){speed();draw();}
        else if(section==KeyboardPage && (key==K_F5 || (click && l.control(2).contains(p.x,p.y))))draw();
        else if(section==SystemPage && (key==K_ENTER || (click && l.control(4).contains(p.x,p.y)))){if(hosted){if(switchTo("Tasks"))return returnFromApp(session);}else settings::SettingsOpen("Tasks");draw();}
        else if(section==SystemPage && key==K_F5)draw();
        else if(section==OtherPage && click){
            if(l.control(0).contains(p.x,p.y))accent();
            else if(l.control(1).contains(p.x,p.y))speaker();
            else if(l.control(2).contains(p.x,p.y))startup();
            else {
                const int row=l.control(5).contains(p.x,p.y)?2:l.control(4).contains(p.x,p.y)?1:0;
                unsigned id;
                if(l.choice(row,0).contains(p.x,p.y))id=0;
                else if(l.choice(row,1).contains(p.x,p.y))id=1;
                else continue;
                if(row==2)chooseProfile(api,session,id);
                else chooseTheme(api,session,row==1,id);
            }
            draw();
        }
        else if(section==TaskPage && api.tasks){
            auto& m=taskMonitor;const TaskColumns c(b);
            if(click && p.x>=b.x && p.x<b.x+b.w) {
                if(p.y>=b.y+65 && p.y<b.y+90)m.changeFilter(unsigned((p.x-b.x)*3/b.w));
                else if(p.y>=c.firstY && p.y<c.firstY+int(c.per)*TaskColumns::RowHeight)m.select(m.top+unsigned((p.y-c.firstY)/TaskColumns::RowHeight));
                else if(p.x<b.x+155 && p.y>=b.y+b.h-54 && p.y<b.y+b.h-31 && m.canEnd())m.end(*api.tasks);
                else continue;
            } else if(key==K_DELETE || (key==K_ENTER && m.confirm))m.end(*api.tasks);
            else if(key==K_F6)m.nextCpuPage();
            else if(key==K_UP || key==K_DOWN || key==K_HOME || key==K_END || key==K_PAGEUP || key==K_PAGEDOWN)m.move(key,c.per);
            else if(key!=K_F5)continue;
            draw();api.log("TASK LIST READY\r\n");
        }
    }
}
}

static os::app::Action providerMain(const os::app::Services* api,os::app::Session& session) {
    using namespace os::app;
    if(!acceptsText(api))return Action::Rejected;
    if(nativeWindow(*api,session,PROVIDER_ID))return graphicalSettings(*api,session);
    if(PROVIDER_PAGE==TaskPage && api->tasks)return showTasks(*api,session.mode.width!=0)==K_F10?Action::Shutdown:returnFromApp(session);
    auto screen=api->conio->field;auto& prefs=session.prefs;bool playing=false;
    const auto& d=*api->display;
    api->log("SETTINGS PROVIDER TEXT READY\r\n");
    for(;;) {
        for(int y=0;y<25;++y)screen(0,y,80,0x17,"");
        screen(0,0,80,0x30,os::module::settingsTitle(PROVIDER_ID));
        char value[32]{};
        if(PROVIDER_PAGE==DisplayPage){
            if(d.count && prefs.videoMode<d.count)desktop::describe(d.modes[prefs.videoMode],value);
            screen(4,4,70,0x1f,"Resolution (Enter or 4 to cycle)");
            screen(4,6,70,0x1e,value);
        }else if(PROVIDER_PAGE==MousePage){
            screen(4,4,70,0x1f,"Pointer speed (Enter or 2)");
            screen(4,6,70,0x1e,!api->mouse?"No mouse":prefs.pointerSpeed==1?"1x":"2x");
        }else if(PROVIDER_PAGE==KeyboardPage){
            screen(4,4,70,0x1f,"Keyboard layout: English (US) / PS/2");
            InterruptStats s{};if(api->interruptStats)api->interruptStats(&s);
            *desktop::number(value,s.keyboard)=0;screen(4,6,40,0x1f,"Keyboard interrupts");screen(45,6,30,0x1e,value);
        }else if(PROVIDER_PAGE==SystemPage){
            screen(4,4,70,0x1f,"OS / x86 32-bit / Ring 3");
            if(api->memory&&api->memory->stats){
                MemoryStats s{};api->memory->stats(&s);
                const uint32_t values[]={s.totalKiB,s.totalKiB-s.freeKiB,s.freeKiB,s.peakKiB};
                const char* labels[]={"RAM total (MiB)","RAM used (MiB)","RAM free (MiB)","RAM peak (MiB)"};
                for(int i=0;i<4;++i){*settings::mib(value,values[i])=0;screen(4,6+i*2,40,0x1f,labels[i]);screen(45,6+i*2,30,0x1e,value);}
#ifdef OS_USER_DOCUMENT
                MemoryDetails detail{};
                if(os::user::memoryDetails(detail)){
                    const uint32_t v[]={s.largestKiB,detail.ownerPages[6]*4,detail.reservedPages*4};
                    const char* l[]={"Largest free (MiB)","Shared RAM (MiB)","Metadata (MiB)"};
                    for(int i=0;i<3;++i){*settings::mib(value,v[i])=0;screen(4,14+i*2,40,0x1f,l[i]);screen(45,14+i*2,30,0x1e,value);}
                    *desktop::number(value,detail.freeExtents)=0;screen(4,20,40,0x1f,"Free extents");screen(45,20,30,0x1e,value);
                }
#endif
            }
        }else if(PROVIDER_PAGE==OtherPage){
            const UiProfile profile;
            screen(4,4,50,0x1f,"1  Accent color");screen(55,4,20,0x1e,prefs.accent==0?"Mint":prefs.accent==1?"Blue":"Amber");
            screen(4,6,50,0x1f,"3  PC speaker test");screen(55,6,20,0x1e,playing?"On":"Off");
            screen(4,8,50,0x1f,"5  Startup mode");screen(55,8,20,0x1e,prefs.startupGraphics?"Graphics":"Text");
            screen(4,10,50,0x1f,"6  Current theme");screen(55,10,20,0x1e,themeName(prefs.theme));
            screen(4,12,50,0x1f,"7  Startup theme");screen(55,12,20,0x1e,themeName(prefs.startupTheme));
            screen(4,14,50,0x1f,"8  UI on restart");screen(55,14,20,0x1e,profile.valid()?profileName(profile.next()):"Unavailable");
            screen(4,16,50,0x1f,"   Session profile");screen(55,16,20,0x1e,profile.valid()?profileName(profile.boot()):"Unavailable");
            screen(4,17,50,0x1f,"   Graphics renderer");
            screen(55,17,20,0x1e,profile.failed()?"Basic (fallback)":profile.rendering()?"Enhanced":session.mode.width?"Basic":"Inactive in text");
            screen(4,19,70,0x1f,!api->link?"Ethernet: no adapter":api->link()?"Ethernet: link up":"Ethernet: link down");
        }
        screen(0,22,80,0x17,session.prefsSaveFailed?"Settings not saved - check system disk.":
               PROVIDER_PAGE==OtherPage?"Current theme applies to this session only.":"Changes saved automatically.");
        screen(0,24,80,0x30,"  Esc Close   F5 Refresh   F10 Power off");
        Pointer p{};const auto key=api->conio->event(session.mode.width?&p:nullptr);
        if(key==K_ESC)return returnFromApp(session);if(key==K_F10)return Action::Shutdown;
        if(PROVIDER_PAGE==DisplayPage && d.count && (key==K_ENTER||key=='4'||key==K_RIGHT||key==K_LEFT)){
            prefs.videoMode=(prefs.videoMode+(key==K_LEFT?d.count-1:1))%d.count;saveNow(session);api->log("DISPLAY CHANGED\r\n");
        }else if(PROVIDER_PAGE==MousePage && api->mouse && (key==K_ENTER||key=='2')){
            prefs.pointerSpeed=3-prefs.pointerSpeed;saveNow(session);
        }else if(PROVIDER_PAGE==OtherPage){
            if(key=='8'){chooseProfile(*api,session,!UiProfile{}.next());continue;}
            if(themeKey(*api,session,key))continue;
            if(key=='1'){prefs.accent=(prefs.accent+1)%3;saveNow(session);api->log("ACCENT CHANGED\r\n");}
            if(key=='3'&&api->tone){playing=!playing;api->tone(playing?440:0);}
            if(key=='5'){prefs.startupGraphics=1-prefs.startupGraphics;saveNow(session);api->log(prefs.startupGraphics?"STARTUP GRAPHICS\r\n":"STARTUP TEXT\r\n");}
        }
    }
}
extern "C" void app_main(unsigned){os::app::runSystem(providerMain,PROVIDER_ID);}
