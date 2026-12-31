#ifndef OS_USER_DOCUMENT
// Non-Ring-3 host/legacy fallback for the platform without a process launcher.
#include "apps/desktop.hpp"
#include "apps/display_modes.hpp"
#include "apps/app_icons.hpp"
#include "apps/task_table_layout.hpp"
#include "apps/task_monitor.hpp"
#include "apps/task_presentation.hpp"
#include "apps/settings_units.hpp"
#include "apps/ui_theme.hpp"
#ifdef OS_USER_DOCUMENT
#include "apps/document_api.hpp"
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
        screen(0,0,80,0x30,"  OS   /   TASK MANAGER                              Esc Settings");
        char cpu[12],ram[48];totalsText(m,cpu,ram);
        screen(2,1,8,0x1f,"CPU");screen(6,1,8,0x1e,m.valid?cpu:"--");
        screen(20,1,5,0x1f,"RAM");screen(25,1,50,0x1e,ram);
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
        screen(2,22,76,0x1b,m.notice?m.notice:m.canEnd()?"RAM: private + owned shared buffers.":"Protected process / RAM: private + owned shared buffers.");
        screen(0,24,80,0x30,m.confirm?" Enter Confirm end    Esc Cancel":" Up/Down Select   Del End task   Tab Filter   F5 Refresh   Esc Back");
        if(first){api.log("TASK LIST READY\r\n");first=false;}
        Pointer p{};const int key=api.conio->event(mouse?&p:nullptr);
        if(key==K_TASK_REFRESH){api.log("TASK STATS REFRESH\r\n");continue;}
        if(key==K_ESC && m.confirm){m.confirm=0;m.notice=nullptr;continue;}
        if(key==K_ESC || key==K_F1 || key==K_F10) {
            if(api.tasks->monitor)api.tasks->monitor(false);return key;
        }
        if(key==K_TAB)m.changeFilter((m.filter+1)%3);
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
    explicit SettingsLayout(const GuiWindow& win) {
        const auto r=win.frame;
        nav={r.x+1,r.y+28,145,r.h-29};
        body={r.x+158,r.y+41,r.w-172,r.h-55};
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
};

Action graphicalSettings(const Services& api,Session& session) {
    using namespace os::app::settings;
    GuiWindow win{};GuiPlacement placement{};
    if(!api.gui->open(&win,&placement,session.mode,session.prefs.accent,"Settings",540,370))return Action::Rejected;
    const auto& g=*api.gdi;const auto& d=*api.display;
    auto& prefs=session.prefs;
    Section section=DisplayPage;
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
    auto selectPage=[&](Section p){
        if(api.tasks && api.tasks->monitor && (section==TaskPage)!=(p==TaskPage))api.tasks->monitor(p==TaskPage);
        section=p;notice=nullptr;if(p==TaskPage)taskMonitor=TaskMonitor{};
    };
    auto rebuild=[&]() {
        count=matches(d.modes,d.count,filter,indices);
        bool present=false;for(unsigned i=0;i<count;++i)if(indices[i]==selected)present=true;
        if(!present && count)selected=indices[0];
        top=0;
    };
    rebuild();
    auto draw=[&]() {
        const SettingsLayout l(win);const auto b=l.body;
        api.gui->begin(&win);
        g.paint(l.nav,0xe0e9f1);
        for(int i=0;i<6;++i){
            auto r=l.category(i);
            if(section==i){g.paint(r,0xbddce9);g.fill(r.x,r.y,3,r.h,desktop::color(prefs.accent));}
            text(r.x+9,r.y+10,r.w-14,pages[i]);
        }
        g.fill(b.x,b.y,b.w,3,desktop::color(prefs.accent));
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
            text(b.x,b.y+53,b.w,"Applications: Ring 3");
            if(api.memory && api.memory->stats) {
                MemoryStats ram{};api.memory->stats(&ram);
                ramMetric(b.x,b.y+80,b.w,"Managed RAM (MiB)",ram.totalKiB);
                ramMetric(b.x,b.y+100,b.w,"Used RAM (MiB)",ram.totalKiB-ram.freeKiB);
                ramMetric(b.x,b.y+120,b.w,"Free RAM (MiB)",ram.freeKiB);
                ramMetric(b.x,b.y+140,b.w,"Peak RAM (MiB)",ram.peakKiB);
            }
            if(api.interruptStats){InterruptStats s{};api.interruptStats(&s);metric(b.x,b.y+165,b.w,"Timer ticks",s.ticks);}
            button(l.control(4),"Task manager (F1)",api.tasks!=nullptr);
        } else if(section==OtherPage) {
            button(l.control(0),prefs.accent==0?"Accent color: Mint":prefs.accent==1?"Accent color: Blue":"Accent color: Amber");
            button(l.control(1),playing?"PC speaker: stop test":"PC speaker: test 440 Hz",api.tone!=nullptr);
            button(l.control(2),prefs.startupGraphics?"Startup: Graphical desktop":"Startup: Text desktop");
            text(b.x,b.y+190,b.w,!api.link?"Ethernet: no adapter":api.link()?"Ethernet: link up":"Ethernet: link down");
            text(b.x,b.y+218,b.w,session.prefsSaveFailed?"Settings not saved - check system disk.":"Changes saved automatically.",0x455c70);
        } else if(api.tasks) {
            auto& m=taskMonitor;m.refresh(*api.tasks);
            const TaskColumns c(b);m.keepVisible(c.per);
            char cpu[12],ram[48];totalsText(m,cpu,ram);
            text(b.x,b.y+32,46,"CPU");text(b.x+46,b.y+32,55,m.valid?cpu:"--",0x195774);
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
            text(b.x,b.y+b.h-24,b.w,m.notice?m.notice:m.canEnd()?"RAM: private + owned shared buffers.":"Protected process / RAM: private + owned shared buffers.",0x455c70);
        }
        api.gui->present(&win);
    };
    draw();api.log("SETTINGS GUI READY\r\n");api.log("SETTINGS READY\r\n");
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
        if(key==K_ESC){if(section==TaskPage && taskMonitor.confirm){taskMonitor.confirm=0;taskMonitor.notice=nullptr;draw();continue;}if(section==TaskPage){selectPage(SystemPage);draw();api.log("SETTINGS READY\r\n");continue;}return returnFromApp(session);}
        if(key==K_F1 && api.tasks){selectPage(TaskPage);draw();api.log("TASK LIST READY\r\n");continue;}
        // Retain the familiar text Settings keyboard shortcuts.
        if(key=='1'){accent();draw();continue;}
        if(key=='2'){speed();draw();continue;}
        if(key=='3'){speaker();draw();continue;}
        if(key=='5'){startup();draw();continue;}
        if(key=='4' && d.count){mode((prefs.videoMode+1)%d.count);selected=prefs.videoMode;filter=All;rebuild();draw();continue;}
        if(key==K_TAB){selectPage(Section((unsigned(section)+1)%6));draw();continue;}
        const SettingsLayout l(win);const auto b=l.body;
        const bool click=key==K_POINTER && (p.pressed&1);
        if(click) {
            bool nav=false;
            for(int i=0;i<6;++i)if(l.category(i).contains(p.x,p.y)){selectPage(Section(i));nav=true;break;}
            if(nav){draw();if(section==TaskPage)api.log("TASK LIST READY\r\n");continue;}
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
        else if(section==SystemPage && (key==K_ENTER || (click && l.control(4).contains(p.x,p.y)))){selectPage(TaskPage);draw();api.log("TASK LIST READY\r\n");}
        else if(section==SystemPage && key==K_F5)draw();
        else if(section==OtherPage && click){if(l.control(0).contains(p.x,p.y))accent();else if(l.control(1).contains(p.x,p.y))speaker();else if(l.control(2).contains(p.x,p.y))startup();else continue;draw();}
        else if(section==TaskPage && api.tasks){
            auto& m=taskMonitor;const TaskColumns c(b);
            if(click && p.x>=b.x && p.x<b.x+b.w) {
                if(p.y>=b.y+65 && p.y<b.y+90)m.changeFilter(unsigned((p.x-b.x)*3/b.w));
                else if(p.y>=c.firstY && p.y<c.firstY+int(c.per)*TaskColumns::RowHeight)m.select(m.top+unsigned((p.y-c.firstY)/TaskColumns::RowHeight));
                else if(p.x<b.x+155 && p.y>=b.y+b.h-54 && p.y<b.y+b.h-31 && m.canEnd())m.end(*api.tasks);
                else continue;
            } else if(key==K_DELETE || (key==K_ENTER && m.confirm))m.end(*api.tasks);
            else if(key==K_UP || key==K_DOWN || key==K_HOME || key==K_END || key==K_PAGEUP || key==K_PAGEDOWN)m.move(key,c.per);
            else if(key!=K_F5)continue;
            draw();api.log("TASK LIST READY\r\n");
        }
    }
}
}

#ifdef OS_USER_DOCUMENT
#include "apps/document_api.hpp"
static os::app::Action systemMain(const os::app::Services* api,os::app::Session& session) {
#else
extern "C" os::app::Action app_main(const os::app::Services* api,os::app::Session& session) {
#endif
    using namespace os::app;
    if (!acceptsText(api)) return Action::Rejected;
    if(nativeWindow(*api,session,os::module::Id::Settings))return graphicalSettings(*api,session);
    auto screen=api->conio->field;
    auto metric=[screen](int x,int y,const char* name,uint32_t value) {
        char text[12];
        *desktop::number(text,value)=0;
        screen(x,y,9,0x17,name);
        screen(x+9,y,10,0x1e,text);
    };
    auto& prefs=session.prefs;
    auto memoryMetric=[screen](int x,int y,const char* name,uint32_t value) {
        char text[12];*settings::mib(text,value)=0;
        screen(x,y,9,0x17,name);screen(x+9,y,10,0x1e,text);
    };
    unsigned focus=0;
    bool playing=false,first=true;
    for (;;) {
        for (int i=0;i<25;++i) screen(0,i,80,0x17,"");
        screen(0,0,80,0x30,session.prefsSaveFailed?"  OS   /   SETTINGS                                     Save failed":"  OS   /   SETTINGS                                     Auto save");
        if (api->tasks) screen(28,0,16,0x30,"[ F1  Tasks ]");
        if (api->interruptStats) {
            InterruptStats stats{};
            api->interruptStats(&stats);
            screen(4,2,5,0x1f,"IRQ");
            metric(10,2,"Timer",stats.ticks);
            metric(31,2,"Keyboard",stats.keyboard);
            metric(54,2,"Mouse",stats.mouse);
        }
        screen(4,4,60,0x1f,"Desktop");
        const auto& d=*api->display;
        const bool available=d.modes && prefs.videoMode<d.count;
        char label[32];
        if (available) desktop::describe(d.modes[prefs.videoMode],label);

        const TuiOption options[]={
            {6,'1',"Accent color",prefs.accent==0 ? "Mint" : prefs.accent==1 ? "Blue" : "Amber",1},
            {8,'2',"Mouse speed",!api->mouse ? "No PS/2 mouse" : prefs.pointerSpeed==1 ? "1x" : "2x",api->mouse},
            {10,'4',"Display mode   /   F6 on desktop",available ? label : "Unavailable",available},
            {12,'5',"Startup mode",prefs.startupGraphics?"Graphical desktop":"Text desktop",1},
            {14,'3',"PC speaker   /   440 Hz test tone",!api->tone ? "Unavailable" : playing ? "On" : "Off",api->tone!=nullptr}
        };
        constexpr unsigned count=sizeof options/sizeof options[0];
        api->tui->menu(options,count,focus);
        screen(4,16,46,0x17,"    Ethernet   /   RTL8139");
        screen(50,16,20,0x1e,!api->link ? "No adapter" : api->link() ? "Link up" : "Link down");
        if (api->memory && api->memory->stats) {
            MemoryStats ram{};
            api->memory->stats(&ram);
            screen(4,18,60,0x1f,"Managed RAM   /   MiB");
            memoryMetric(8,20,"Total",ram.totalKiB);
            memoryMetric(31,20,"Used",ram.totalKiB-ram.freeKiB);
            memoryMetric(54,20,"Free",ram.freeKiB);
            memoryMetric(8,22,"Largest",ram.largestKiB);
            memoryMetric(31,22,"Peak",ram.peakKiB);
            metric(54,22,"Blocks",ram.blocks);
        }
        screen(0,24,80,0x30,"  Up/Down Select   Enter or 1-5 Change   Esc Return   F10 Sync & exit");
        if (first) { api->log("SETTINGS READY\r\n"); first=false; }
        Pointer pointer{};
        int k=api->conio->event(session.mode.width ? &pointer : nullptr);
        if (api->tasks && (k==K_F1 || (k==K_POINTER && (pointer.pressed&1) &&
            pointer.row==0 && pointer.column>=28 && pointer.column<41))) {
            if (showTasks(*api,session.mode.width!=0)==K_F10) return Action::Shutdown;
            first=true;
            continue;
        }
        if (k==K_F10) return Action::Shutdown;
        if (k==K_ESC) return returnFromApp(session);
        k=api->tui->menuKey(options,count,&focus,k,&pointer);
        if (k=='1') { prefs.accent=(prefs.accent+1)%3; saveNow(session); api->log("ACCENT CHANGED\r\n"); }
        if (k=='2' && api->mouse) { prefs.pointerSpeed=3-prefs.pointerSpeed; saveNow(session); }
        if (k=='5') { prefs.startupGraphics=1-prefs.startupGraphics; saveNow(session); api->log(prefs.startupGraphics?"STARTUP GRAPHICS\r\n":"STARTUP TEXT\r\n"); }
        if (k=='4' && available) {
            prefs.videoMode=(prefs.videoMode+1)%d.count; saveNow(session);
            api->log("DISPLAY CHANGED\r\n");
        }
        if (k=='3' && api->tone) {
            playing=!playing;
            api->tone(playing ? 440 : 0);
        }
    }
}

#ifdef OS_USER_DOCUMENT
extern "C" void app_main(unsigned) {os::app::runSystem(systemMain,os::module::Id::Settings);}
#endif

#else
#include "apps/settings_api.hpp"
#include "apps/desktop.hpp"
#include "apps/document_api.hpp"
#include "apps/app_icons.hpp"
#include "apps/ui_theme.hpp"

namespace {
using namespace os::app;
using namespace os::app::settings;
Action aggregate(const Services* api,Session& session) {
    if(!acceptsText(api))return Action::Rejected;
    Catalog catalog;
    const bool valid=load(catalog);
    if(!valid)catalog.count=0;
    unsigned selected=0,top=0;
    const char* notice=nullptr;
    const auto launch=[&](const SectionEntry* row){
        auto rc=open(row);
        notice=rc==os::user::Ok?nullptr:rc==os::user::Interrupted?"Shutdown requested":"Section unavailable or already running.";
        return rc;
    };
    const auto byKey=[&](const char* key){return launch(catalog.find(key));};
    const auto move=[&](int key,unsigned rows){
        if(!catalog.count)return;
        if(key==K_UP && selected)--selected;
        else if((key==K_DOWN || key==K_TAB)&&selected+1<catalog.count)++selected;
        else if(key==K_HOME)selected=0;
        else if(key==K_END)selected=catalog.count-1;
        else if(key==K_PAGEUP)selected=selected>rows?selected-rows:0;
        else if(key==K_PAGEDOWN)selected=selected+rows<catalog.count?selected+rows:catalog.count-1;
        if(selected<top)top=selected;
        if(selected>=top+rows)top=selected-rows+1;
    };
    if(nativeWindow(*api,session,os::module::Id::Settings)){
        GuiWindow win{};GuiPlacement placement{};
        if(!api->gui->open(&win,&placement,session.mode,session.prefs.accent,"Settings",540,370))return Action::Rejected;
        const auto& g=*api->gdi;
        api->log("SETTINGS GUI READY\r\n");api->log("SETTINGS CATALOG READY\r\n");api->log("SETTINGS READY\r\n");
        for(;;){
            if(valid && catalog.count && !notice){
                const auto result=embed(catalog.rows[selected],selected);
                if(result==os::user::Ok)return returnFromApp(session);
                if(result==os::user::Interrupted)return Action::Shutdown;
                if(result>=1 && result<=catalog.count){selected=result-1;continue;}
                notice="Section unavailable. Select another section.";
            }
            const auto frame=win.frame;
            const GdiRect nav{frame.x+1,frame.y+28,145,frame.h-29};
            const int x=frame.x+158,y=frame.y+41,w=frame.w-172;
            const unsigned per=unsigned(nav.h>24?(nav.h-24)/35:1);
            if(catalog.count && selected>=top+per)top=selected-per+1;
            api->gui->begin(&win);
            g.paint(nav,theme::SidebarBg);
            theme::vline(g.fill,nav.x+nav.w-1,nav.y,nav.h,theme::SidebarEdge);
            g.caption(x,y,w,theme::TextPrimary,"System settings");
            theme::hline(g.fill,x,y+21,w,theme::HeaderLine);
            for(unsigned i=0;i<per && top+i<catalog.count;++i){
                auto& row=catalog.rows[top+i];GdiRect r{nav.x+6,nav.y+10+int(i)*35,nav.w-13,30};
                if(top+i==selected){
                    theme::gradientV(g.fill,r.x,r.y,r.w,r.h,theme::SelectedNavHi,theme::SelectedNavBg);
                    theme::outline(g.fill,r.x,r.y,r.w,r.h,theme::SelectedNavBorder);
                }
                icons::application(g.fill,r.x+5,r.y+4,row.iconProgram,22);
                g.caption(r.x+30,r.y+7,r.w-31,top+i==selected?theme::SelectedText:theme::TextPrimary,row.name);
            }
            g.caption(x,y+40,w,0x455c70,!valid?"Invalid settings.cfg catalog":notice?notice:!catalog.count?"No sections enabled":"Select a section.");
            api->gui->present(&win);
            Pointer p{};int key=api->event(&p);auto op=api->gui->input(&win,key,&p);
            if(op==GUI_CLOSE || key==K_ESC)return returnFromApp(session);
            if(key==K_F10)return Action::Shutdown;
            if(op==GUI_HANDLED || op==GUI_MOVED || op==GUI_RESIZED || op==GUI_MAXIMIZED || op==GUI_RESTORED)continue;
            if(key==K_F1){if(const auto* row=catalog.find("Tasks")){selected=unsigned(row-catalog.rows);notice=nullptr;}continue;}
            if(key==K_POINTER && (p.pressed&1) && nav.contains(p.x,p.y) && p.y>=nav.y+12){
                const unsigned i=unsigned(p.y-nav.y-12)/35;
                if(i<per && top+i<catalog.count){selected=top+i;notice=nullptr;}
            }else if(key==K_ENTER && catalog.count){notice=nullptr;}
            else move(key,per);
        }
    }
    api->log("SETTINGS CATALOG READY\r\n");api->log("SETTINGS READY\r\n");
    auto screen=api->conio->field;
    for(;;){
        for(int y=0;y<25;++y)screen(0,y,80,0x17,"");
        screen(0,0,80,0x30,"  OS   /   SETTINGS");
        for(unsigned i=0;i<16 && top+i<catalog.count;++i)
            screen(4,3+int(i),70,selected==top+i?0x30:0x17,catalog.rows[top+i].name);
        screen(4,21,74,0x1b,!valid?"Invalid settings.cfg catalog":notice?notice:!catalog.count?"No sections enabled":"Enter opens a separate program.");
        screen(0,24,80,0x30," Up/Down Select    Enter Open    F1 Tasks    Esc Close    F10 Off");
        Pointer p{};const auto key=api->conio->event(session.mode.width?&p:nullptr);
        if(key==K_ESC)return returnFromApp(session);
        if(key==K_F10)return Action::Shutdown;
        if(key==K_F1){if(byKey("Tasks")==os::user::Interrupted)return Action::Shutdown;}
        else if(key==K_ENTER && catalog.count){if(launch(&catalog.rows[selected])==os::user::Interrupted)return Action::Shutdown;}
        else move(key,16);
    }
}
}
extern "C" void app_main(unsigned) {os::app::runSystem(aggregate,os::module::Id::Settings);}
#endif
