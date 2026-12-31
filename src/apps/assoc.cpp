#include "apps/association_api.hpp"
#include "apps/document_api.hpp"
#include "apps/settings_api.hpp"
#include "apps/association_display.hpp"
#include "apps/file_dialog_api.hpp"
#include "apps/desktop.hpp"
#include "apps/ui_theme.hpp"

namespace {
using namespace os;
using namespace os::app;
using namespace os::app::associations;
namespace view=association_display;
Action providerMain(const Services* api,Session& session){
    if(!acceptsText(api))return Action::Rejected;
    GuiWindow win{};GuiPlacement placement{};
    const bool gui=nativeWindow(*api,session,module::Id::AssociationConfig);
    if(gui&&!api->gui->open(&win,&placement,session.mode,session.prefs.accent,"File types",540,370))return Action::Rejected;
    const unsigned active=settings::hostedIndex();const bool hosted=gui&&active!=user::Invalid;
    settings::Catalog sections{};
    if(hosted&&(!settings::load(sections)||active>=sections.count))return Action::Rejected;
    user::AssociationSnapshot snapshot{},next{};
    associations::Catalog rules;
    unsigned cursor=0,top=0,count=0,indices[MaxRules]{},counts[view::CategoryCount]{};
    view::Category filter=view::All;
    char search[64]{};TuiEdit edit{search,sizeof search,0,0};bool searching=false;
    const char* status="Choose a file type to change its default app.";
    const auto rebuild=[&](bool keep){
        const unsigned previous=(keep&&cursor<count)?indices[cursor]:MaxRules;
        count=0;for(auto& n:counts)n=0;
        for(unsigned k=0;k<rules.count;++k){
            char key[KeySize],target[TargetSize];rules.get(snapshot.text,k,key,target);
            ++counts[view::All];++counts[view::category(key)];
        }
        // Image formats are visible first on the default All page.
        // Text mode retains the original config order.
        for(unsigned pass=1;pass<(gui?unsigned(view::CategoryCount):2u);++pass)
            for(unsigned k=0;k<rules.count;++k){
                char key[KeySize],target[TargetSize];rules.get(snapshot.text,k,key,target);
                const auto cat=view::category(key);if(gui&&unsigned(cat)!=pass)continue;
                if(filter!=view::All&&cat!=filter)continue;
                Path p;user::ApplicationMetadataResult meta{};const char* name=Path::parse(target,p)==Error::ok?view::name(p,meta):target;
                if(!view::contains(key,search)&&!view::contains(target,search)&&!view::contains(name,search)&&!view::contains(view::description(key),search))continue;
                indices[count++]=k;
            }
        cursor=0;top=0;
        for(unsigned i=0;i<count;++i)if(indices[i]==previous){cursor=i;break;}
    };
    auto refresh=[&](){
        if(!associations::load(snapshot)||!rules.parse(snapshot.text)){status="Cannot read associations";rules.count=0;rebuild(false);return false;}
        rebuild(true);return true;
    };
    refresh();
    auto commit=[&](){
        next.revision=snapshot.revision;
        const auto rc=user::invoke(user::Call::AssociationWrite,user::address(&next));
        if(rc==user::Ok){refresh();status="Saved. Changes apply immediately.";}
        else if(rc==user::Busy){refresh();status="Rules changed in another window. Try again.";}
        else status=rc==user::BadArgument?"Invalid or duplicate association.":"Cannot save configuration.";
    };
    auto prompt=[&](const char* heading,const char* message,char* buffer,unsigned cap){
        TuiEdit entry{buffer,cap,unsigned(strlen(buffer)),0};
        TuiDialog d{heading,message,nullptr,"OK",&entry,0,1};
        if(gui){api->gui->dialog(&win,&d);api->log("ASSOCIATION PROMPT\r\n");return api->gui->readDialog(&win,&d)==TUI_ACCEPT;}
        api->tui->dialog(&d);return api->tui->readDialog(&d,false)==TUI_ACCEPT;
    };
    auto confirm=[&](const char* title,const char* message,const char* detail,const char* action){
        TuiDialog d{title,message,detail,action,nullptr,0,0};
        if(gui){api->gui->dialog(&win,&d);return api->gui->readDialog(&win,&d)==TUI_ACCEPT;}
        api->tui->dialog(&d);return api->tui->readDialog(&d,false)==TUI_ACCEPT;
    };
    auto modify=[&](bool add){
        char key[KeySize]{},program[TargetSize]{};
        if(!add&&cursor<count)rules.get(snapshot.text,indices[cursor],key,program);
        else if(!add)return;
        if(add&&!prompt("Add association","Extension (.ABC) or exact file name",key,sizeof key))return;
        if(!validKey(key)){status="Invalid or protected file type.";return;}
        if(gui){
            user::ModalResponse choice{};
            uint32_t error;const int rc=user::chooseAssociationApplication(key,program,choice,&error);
            if(rc!=user::FileDialogAccept){
                if(rc!=user::FileDialogError)return;
                status=user::apiError(error);
                if(!user::dialogFallbackAllowed(error) || !prompt("Default application","Chooser unavailable; enter .app path",program,sizeof program))return;
            }else
            if(!user::modalCopy(program,sizeof program,choice.path)){status="Application path too long.";return;}
        }else if(!prompt("Default application","Absolute path to an .app executable",program,sizeof program))return;
        next={};
        if(!change(snapshot.text,add?rules.count:indices[cursor],key,program,false,next.text)){status="Invalid/duplicate rule or catalog is full.";return;}
        commit();
    };
    auto remove=[&](){
        if(!count)return;
        char key[KeySize],program[TargetSize];rules.get(snapshot.text,indices[cursor],key,program);
        if(!confirm("Remove association","Remove the default application for this type?",key,"Remove"))return;
        next={};if(change(snapshot.text,indices[cursor],"","",true,next.text))commit();
    };
    auto reset=[&](){
        if(!confirm("Restore defaults","Replace all file type associations?","Custom associations will be removed.","Reset"))return;
        next={};memcpy(next.text,Defaults,sizeof Defaults);commit();
    };
    auto body=[&](){const auto r=win.frame;return GdiRect{r.x+(hosted?158:14),r.y+41,r.w-(hosted?172:28),r.h-55};};
    auto nav=[&](){const auto r=win.frame;return GdiRect{r.x+1,r.y+28,145,r.h-29};};
    constexpr int RowHeight=42,ListY=109;
    auto visible=[&](){int n=gui?(body().h-ListY-81)/RowHeight:16;return unsigned(n>0?n:1);};
    auto tab=[&](GdiRect b,unsigned i){return GdiRect{b.x+int(i)*b.w/4,b.y+38,b.w/4-3,25};};
    auto searchBox=[&](GdiRect b){return GdiRect{b.x,b.y+70,b.w-42,28};};
    auto clearBox=[&](GdiRect b){return GdiRect{b.x+b.w-36,b.y+70,36,28};};
    auto row=[&](GdiRect b,unsigned i){return GdiRect{b.x,b.y+ListY+int(i-top)*RowHeight,b.w,RowHeight-3};};
    auto changeBox=[&](GdiRect r){return GdiRect{r.x+r.w-78,r.y+7,71,25};};
    auto pageButton=[&](GdiRect b,bool forward){return GdiRect{b.x+b.w-(forward?65:134),b.y+b.h-78,65,23};};
    auto action=[&](GdiRect b,int i){return GdiRect{b.x+i*b.w/3,b.y+b.h-46,b.w/3-3,23};};
    const char* cats[]={"All","Images","Text","Other"};
    auto chooseFilter=[&](view::Category f){filter=f;searching=false;rebuild(false);status="Choose a file type to change its default app.";
        api->log(f==view::All?"ASSOCIATION FILTER ALL\r\n":f==view::Images?"ASSOCIATION FILTER IMAGES\r\n":f==view::Text?"ASSOCIATION FILTER TEXT\r\n":"ASSOCIATION FILTER OTHER\r\n");};
    auto draw=[&](){
        const unsigned per=visible();
        if(cursor<top)top=cursor;if(cursor>=top+per)top=cursor-per+1;
        if(top&&top+per>count)top=count>per?count-per:0;
        if(gui){
            const auto& g=*api->gdi;const auto b=body();const unsigned accent=desktop::color(session.prefs.accent);
            api->gui->begin(&win);
            if(hosted){
                auto n=nav();g.paint(n,theme::SidebarBg);
                theme::vline(g.fill,n.x+n.w-1,n.y,n.h,theme::SidebarEdge);
                const unsigned slots=unsigned(n.h>24?(n.h-24)/35:1),first=active>=slots?active-slots+1:0;
                for(unsigned i=first;i<sections.count&&i<first+slots;++i){
                    GdiRect r{n.x+6,n.y+10+int(i-first)*35,n.w-13,30};
                    if(i==active){
                        theme::gradientV(g.fill,r.x,r.y,r.w,r.h,theme::SelectedNavHi,theme::SelectedNavBg);
                        theme::outline(g.fill,r.x,r.y,r.w,r.h,theme::SelectedNavBorder);
                    }
                    icons::application(g.fill,r.x+5,r.y+4,sections.rows[i].iconProgram,22);
                    g.caption(r.x+30,r.y+7,r.w-31,i==active?theme::SelectedText:theme::TextPrimary,sections.rows[i].name);
                }
            }
            theme::hline(g.fill,b.x,b.y,b.w,theme::HeaderLine);
            g.caption(b.x,b.y+12,b.w,0x20364a,"Default applications by file type");
            for(unsigned i=0;i<view::CategoryCount;++i){
                auto t=tab(b,i);char label[24];char* p=label;
                for(const char* c=cats[i];*c;++c)*p++=*c;*p++=' ';*p++='(';p=desktop::number(p,counts[i]);*p++=')';*p=0;
                g.paint(t,filter==i?0xbddce9:0xe0e9f1);
                if(filter==i)g.fill(t.x,t.y+t.h-2,t.w,2,accent);
                g.caption(t.x+5,t.y+6,t.w-8,0x20364a,label);
            }
            const auto s=searchBox(b);
            g.paint(s,searching?0x99cfce:0xc9d8e4);g.fill(s.x+1,s.y+1,s.w-2,s.h-2,0xffffff);
            g.caption(s.x+7,s.y+7,s.w-10,search[0]?0x20364a:0x688094,search[0]?search:"Search extension or application  (F3)");
            if(searching){int x=s.x+7+int(edit.cursor)*8;if(x>s.x+s.w-5)x=s.x+s.w-5;g.fill(x,s.y+6,1,16,0x20364a);}
            api->gui->button(clearBox(b),"X",search[0]!=0);
            for(unsigned i=top;i<count&&i<top+per;++i){
                char key[KeySize],program[TargetSize];rules.get(snapshot.text,indices[i],key,program);
                const auto r=row(b,i);g.paint(r,i==cursor?0xd0e5ed:0xffffff);
                if(i==cursor)g.fill(r.x,r.y,3,r.h,accent);
                const int split=r.x+(r.w>500?175:r.w/3);
                g.caption(r.x+9,r.y+5,split-r.x-12,0x20364a,key);
                g.caption(r.x+9,r.y+22,split-r.x-12,0x688094,view::description(key));
                Path p;if(Path::parse(program,p)==Error::ok){
                    user::ApplicationMetadataResult meta{};const char* title=view::name(p,meta);const auto button=changeBox(r);view::icon(g.fill,split,r.y+6,meta,27);
                    g.label(split+33,r.y+5,button.x-split-38,0x20364a,title);
                    g.label(split+33,r.y+22,button.x-split-38,0x688094,program);
                    api->gui->button(button,"Change",1);
                }
            }
            if(!count)g.caption(b.x+7,b.y+ListY+12,b.w-14,0x688094,"No matching file types. Add a rule or clear search.");
            char range[48];char* p=range;
            if(count){p=desktop::number(p,top+1);*p++='-';p=desktop::number(p,top+per<count?top+per:count);}
            else *p++='0';
            const char* of=" of ";while(*of)*p++=*of++;p=desktop::number(p,count);*p=0;
            g.caption(b.x,b.y+b.h-72,b.w-140,0x526b80,range);
            api->gui->button(pageButton(b,false),"Prev",top!=0);
            api->gui->button(pageButton(b,true),"Next",top+per<count);
            const char* labels[]={"Add F2","Remove Del","Reset F4"};
            for(int i=0;i<3;++i)api->gui->button(action(b,i),labels[i],i!=1||count);
            g.caption(b.x,b.y+b.h-17,b.w,0x455c70,status);api->gui->present(&win);
        }else{
            auto field=api->conio->field;for(int y=0;y<25;++y)field(0,y,80,0x17,"");
            field(0,0,80,0x30," OS / FILE TYPES");field(2,2,16,0x1f,"File type");field(20,2,59,0x1f,"Application path");
            for(unsigned i=top;i<count&&i<top+per;++i){
                char key[KeySize],program[TargetSize];rules.get(snapshot.text,indices[i],key,program);
                unsigned color=i==cursor?0x30:0x17;field(2,4+i-top,17,color,key);field(20,4+i-top,59,color,program);
            }
            field(0,22,80,0x17,status);field(0,24,80,0x30," F2 Add  Enter Change  Del Remove  F4 Reset  F5 Refresh  Esc Close");
        }
    };
    draw();api->log("ASSOCIATIONS READY\r\n");
    for(;;){
        Pointer p{};int key=gui?api->event(&p):api->conio->event(nullptr);
        if(gui){
            const int op=api->gui->input(&win,key,&p);
            if(op==GUI_CLOSE)return returnFromApp(session);
            if(op==GUI_HANDLED)continue;
            if(key==K_WINDOW_REFRESH){refresh();draw();continue;}
            if(op!=GUI_PASS){draw();continue;}
            if(hosted&&key==K_TAB){if(settings::selectHosted((active+1)%sections.count))return returnFromApp(session);}
            if(hosted&&key==K_F1){const auto* task=sections.find("Tasks");if(task&&settings::selectHosted(unsigned(task-sections.rows)))return returnFromApp(session);}
            if(key==K_F6){chooseFilter(view::Category((unsigned(filter)+1)%view::CategoryCount));draw();continue;}
            if(key==K_F3){searching=true;draw();continue;}
            if(key==K_POINTER&&(p.pressed&1)){
                const auto b=body(),n=nav();
                if(hosted&&n.contains(p.x,p.y)){
                    const unsigned slots=unsigned(n.h>24?(n.h-24)/35:1),first=active>=slots?active-slots+1:0;
                    if(p.y>=n.y+12){unsigned i=first+unsigned(p.y-n.y-12)/35;if(i<sections.count&&i!=active&&settings::selectHosted(i))return returnFromApp(session);}
                    continue;
                }
                bool hit=false;for(unsigned i=0;i<view::CategoryCount;++i)if(tab(b,i).contains(p.x,p.y)){chooseFilter(view::Category(i));hit=true;break;}
                if(hit){draw();continue;}
                if(searchBox(b).contains(p.x,p.y)){searching=true;edit.cursor=unsigned(strlen(search));draw();continue;}
                if(clearBox(b).contains(p.x,p.y)){search[0]=0;edit.cursor=0;searching=true;rebuild(false);draw();continue;}
                searching=false;
                for(unsigned i=top;i<count&&i<top+visible();++i)if(row(b,i).contains(p.x,p.y)){
                    cursor=i;hit=true;if(changeBox(row(b,i)).contains(p.x,p.y))modify(false);break;
                }
                if(hit){draw();continue;}
                if(pageButton(b,false).contains(p.x,p.y))key=K_PAGEUP;
                else if(pageButton(b,true).contains(p.x,p.y))key=K_PAGEDOWN;
                else for(int i=0;i<3;++i)if(action(b,i).contains(p.x,p.y)){const int keys[]={K_F2,K_DELETE,K_F4};key=keys[i];break;}
            }
            if(searching){
                if(key==K_ESC||key==K_ENTER||key==K_DOWN){searching=false;draw();continue;}
                if(key==K_BACK||key==K_DELETE||key==K_LEFT||key==K_RIGHT||key==K_HOME||key==K_END||(key>=32&&key<127)){
                    if(api->tui->editKey(&edit,key))rebuild(false);draw();continue;
                }
            }
        }
        if(key==K_ESC)return returnFromApp(session);
        if(key==K_F10)return Action::Shutdown;
        if(key==K_F2)modify(true);
        else if(key==K_ENTER)modify(false);
        else if(key==K_DELETE)remove();
        else if(key==K_F4)reset();
        else if(key==K_F5)refresh();
        else if(key==K_UP&&cursor)--cursor;
        else if(key==K_DOWN&&cursor+1<count)++cursor;
        else if(key==K_HOME)cursor=0;
        else if(key==K_END&&count)cursor=count-1;
        else if(key==K_PAGEUP){cursor=top>visible()?top-visible():0;top=cursor;}
        else if(key==K_PAGEDOWN&&top+visible()<count){cursor=top+visible();top=cursor;}
        else continue;
        draw();
    }
}
}
extern "C" void app_main(unsigned){os::app::runSystem(providerMain,os::module::Id::AssociationConfig);}
