#include "apps/app_registry_api.hpp"
#include "apps/user_libraries.hpp"
#include "apps/file_dialog_api.hpp"
#include "apps/app_icons.hpp"
#include "apps/double_click.hpp"
#include "apps/launcher_grid.hpp"
#include "apps/scroll_api.hpp"
#include "apps/ui_theme.hpp"
#include "apps/ui_transition.hpp"
#include "core/font_metrics.h"

namespace {
using namespace os;using namespace os::user;
constexpr const char* builtinPaths[]={
// Only public APPS modules are included; system components, settings providers
// and developer tools never pollute the launcher.
#define APP_PATH_APPS(name) OS_MODULE_PATH(APPS,name),
#define APP_PATH_SYSTEM(name)
#define APP_PATH_TOOLS(name)
#define APP_PATH_SETTINGS(name)
#define APP_PATH_LIBS(name)
#define APP_PATH_FILETYPES(name)
#define APP_PATH_DRIVERS(name)
#define OS_MODULE(value,symbol,name,role,address,folder) APP_PATH_##folder(name)
#include "core/modules.def"
#undef OS_MODULE
};
constexpr unsigned Builtins=sizeof builtinPaths/sizeof builtinPaths[0];
struct Launcher {
    UserGdi gdi{};UserGui gui{};WindowInfo win{};SurfaceView surface{};
    AppRegistrySnapshot registry{};AppDetails details{};Path highlighted{};
    unsigned count{},selected{},top{},tileTop{};bool closed=false,confirm=false,management=false;
    const char* status=nullptr;
    app::DoubleClick clicks{};app::ScrollBar scroll{};
    app::PointerPulse pulse{};
    bool at(unsigned index,Path& out){
        if(index<Builtins)return Path::parse(builtinPaths[index],out)==Error::ok;
        const char* pos=registry.text+10;unsigned i=Builtins;while(*pos){Path p;if(!app::registry::next(pos,p))return false;if(i++==index){out=p;return true;}}return false;
    }
    void read(){
        if(registryRead(registry)!=Ok||!app::registry::valid(registry.text)){registry={};memcpy(registry.text,"Version=1\n",11);status="Cannot read application registry";}
        count=Builtins;const char* pos=registry.text+10;while(*pos){Path p;if(!app::registry::next(pos,p))break;++count;}
        if(selected>=count)selected=count-1;select(selected);
    }
    void select(unsigned i){selected=i;confirm=false;if(!management)status=nullptr;details={};details.art=-1;highlighted={};if(at(i,highlighted))registryDetails(highlighted,details);}
    int w()const{return int(win.width);}int h()const{return int(win.height);}
    unsigned visible()const{int n=(h()-160)/34;return n>0?unsigned(n):1;}
    GdiRect button(unsigned i)const{int a=w()-16;return {8+int(i)*a/5,h()-31,int(i+1)*a/5-int(i)*a/5-4,25};}
    GdiRect manageButton()const{return {12,h()-34,158,26};}
    GdiRect prevButton()const{return {w()-156,h()-34,70,26};}
    GdiRect nextButton()const{return {w()-82,h()-34,70,26};}
    app::launcher::Grid grid()const{return {w()-16,h(),Builtins,count>=Builtins?count-Builtins:0};}
        GdiRect scrollTrack()const{return {w()-16,management?31:12,14,management?int(visible())*34:h()-54};}
    bool scrollInput(int k,const Pointer& p){
        if(management){if(!scroll.input(k,p,scrollTrack(),count,visible(),top))return false;
            if(selected<top||selected>=top+visible())select(top);
        }else{const auto l=grid();if(!scroll.input(k,p,scrollTrack(),l.totalRows,l.rows,tileTop,1))return false;
            const auto r=l.row(selected);if(r<tileTop||r>=tileTop+l.rows)select(l.index(tileTop,0));
        }
        clicks.reset();return true;
    }
    void label(int x,int y,int width,const char* value,uint32_t color=0x253b50){if(width>0)gdi.draw.label(x,y,width,color,value);}
    void switchView(bool manage){management=manage;confirm=false;clicks.reset();top=tileTop=0;scroll={};read();status=manage?"Choose an application or register a portable .app.":nullptr;log(manage?"APP MANAGEMENT READY\r\n":"APP GRID READY\r\n");}
    void tiles(){
        auto& g=gdi.draw;const auto layout=grid();
        tileTop=layout.follow(selected,tileTop);
        for(unsigned r=tileTop;r<layout.totalRows&&r-tileTop<layout.rows;++r){
            const int y=app::launcher::Grid::Margin+int(r-tileTop)*app::launcher::Grid::RowHeight;
            if(r==tileTop||r==layout.systemRows)label(12,y,w()-24,r<layout.systemRows?"System applications":"User applications",app::theme::TextMuted);
            for(unsigned c=0;c<layout.columns;++c){
                const unsigned i=layout.index(r,c);if(i>=count)continue;
                Path path;if(!at(i,path))continue;AppDetails item{};item.art=-1;
                if(i==selected)item=details;else registryDetails(path,item);
                const auto t=layout.tile(r,c,tileTop);
                if(app::theme::aurora()){
                    app::theme::panel(g.fill,t.x,t.y,t.w,t.h,i==selected?0xf6f8fb:0xebedf2);
                    if(i==selected)app::theme::rounded(g.fill,t.x+t.w/2-13,t.y+t.h-4,26,2,1,app::theme::SelectedRowBar);
                }else if(i==selected){
                    app::theme::gradientV(g.fill,t.x,t.y,t.w,t.h,0xd9edf5,app::theme::SelectedRowBg);
                    app::theme::outline(g.fill,t.x,t.y,t.w,t.h,app::theme::SelectedNavBorder);
                    app::theme::hline(g.fill,t.x+1,t.y+1,t.w-2,0xffffff);
                }else{
                    g.fill(t.x,t.y,t.w,t.h,app::theme::PanelBg);
                    app::theme::outline(g.fill,t.x,t.y,t.w,t.h,0xc8dbe6);
                }
                app::icons::application(g.fill,t.x+(t.w-44)/2,t.y+5,module::presentedIcon(module::Id::External,item.art),44);
                const char* name=item.name[0]?item.name:path.name();
                int width=int(strlen(name))*GUI_FONT_W;if(width>t.w-10)width=t.w-10;
                label(t.x+(t.w-width)/2,t.y+53,width,name,item.available?app::theme::TextPrimary:app::theme::TextDisabled);
                if(!item.available)label(t.x+7,t.y+65,t.w-14,"Unavailable",app::theme::TextDisabled);
            }
        }
        scroll.draw(g,scrollTrack(),layout.totalRows,layout.rows,tileTop);
        if(!app::theme::aurora())app::theme::gradientV(g.fill,0,h()-42,w(),42,app::theme::PanelBg,app::theme::HeaderBg);
        g.fill(0,h()-42,w(),1,app::theme::HeaderLine);
        gui.ui.button(manageButton(),"Manage apps [F2]",true);
        if(layout.totalRows>layout.rows){
            gui.ui.button(prevButton(),"Prev",tileTop>0);
            gui.ui.button(nextButton(),"Next",tileTop+layout.rows<layout.totalRows);
        }
        if(status)label(176,h()-28,w()-188-(layout.totalRows>layout.rows?150:0),status,0x9a541e);
    }
    bool paint(){
        app::theme::select(activeTheme(invoke(Call::ThemeState)));
        if(surfaceAcquire(win.handle,surface)!=Ok)return false;
        const GdiSurface target{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};if(!gdi.surface(&target))return false;
        auto& g=gdi.draw;
        if(app::theme::aurora())app::theme::gradientV(g.fill,0,0,w(),h(),0xd8dce6,0xcbd2dc);
        else app::theme::gradientV(g.fill,0,0,w(),h(),0xf2f7fa,0xe3eef4);
        app::theme::hline(g.fill,0,0,w(),app::theme::WindowBorderHi);
        if(!management){tiles();return surfaceSubmit(win.handle,surface,{0,0,w(),h()})==Ok;}
        label(10,9,w()-118,"Manage applications");
        gui.ui.button({w()-104,4,96,23},"Back",true);
        const unsigned page=visible();if(selected<top)top=selected;if(selected>=top+page)top=selected-page+1;
        for(unsigned j=top;j<count&&j-top<page;++j){Path path;if(!at(j,path))break;AppDetails item{};item.art=-1;
            if(j==selected)item=details;else registryDetails(path,item);
            const int y=31+int(j-top)*34;g.fill(8,y,w()-16,33,j==selected?0xc0dde9:j&1?0xe4ecf1:0xffffff);
            app::icons::application(g.fill,13,y+4,module::presentedIcon(module::Id::External,item.art),24);
            label(44,y+2,w()-60,item.name[0]?item.name:path.name(),item.available?0x253b50:0x82909b);
            label(44,y+17,w()-60,item.available?path.text():"Unavailable - drive or file missing",0x526b80);
        }
        scroll.draw(g,scrollTrack(),count,page,top);const int info=h()-126;g.fill(8,info,w()-16,74,0xe4ecf1);
        label(13,info+5,w()-26,highlighted.text());label(13,info+23,78,"Version:");label(94,info+23,w()/2-102,details.version[0]?details.version:"Unknown");
        label(w()/2,info+23,66,"Author:");label(w()/2+67,info+23,w()/2-80,details.author[0]?details.author:"Unknown");
        label(13,info+43,62,"Types:");label(75,info+43,w()-90,details.extensions[0]?details.extensions:"Not declared");
        label(10,h()-48,w()-20,confirm?"Set this app as default for all declared types? Enter / Esc":status,confirm?0x9a541e:0x526b80);
        const char* labels[]={"Launch","Register F2","Remove Del","Shortcut F3","Defaults F4"};
        for(unsigned i=0;i<5;++i)gui.ui.button(button(i),labels[i],i==1||i==2&&selected>=Builtins||i!=2&&details.available&&(i!=4||details.extensions[0]));
        return surfaceSubmit(win.handle,surface,{0,0,w(),h()})==Ok;
    }
    void control(AppRegistryOperation op,const Path& p){
        const auto rc=registryControl(op,p,registry.revision);
        if(op==AppLaunchRegistered&&rc==Ok){log("APP MENU LAUNCH\r\n");closed=true;return;}
        if(rc==Ok){status=op==AppRegister?"Application registered; free file types associated":op==AppUnregister?"Removed from registry (file unchanged)":op==AppCreateShortcut?"Shortcut created on Desktop":"Default types saved";
            log(op==AppRegister?"APP REGISTER OK\r\n":op==AppUnregister?"APP UNREGISTER OK\r\n":op==AppCreateShortcut?"APP SHORTCUT OK\r\n":"APP DEFAULTS OK\r\n");}
        else status=user::apiError(rc);
        read();if(op==AppRegister&&app::registry::contains(registry.text,p))for(unsigned i=Builtins;i<count;++i){Path row;if(at(i,row)&&app::file_open::same(row.text(),p.text())){select(i);break;}}
        if(!management&&rc!=Ok)status=user::apiError(rc);
        if(op==AppRegister&&rc!=Ok&&app::registry::contains(registry.text,p))status="Registered; file associations could not all be saved";
    }
    void browse(){
        FileDialogRequest request{FileOpen,nullptr,nullptr,"Applications","app"};FileDialogResult result{};uint32_t error=Ok;
        const int rc=showFileDialog(request,result,&error);if(rc==FileDialogAccept){Path path;if(Path::parse(result.path,path)==Error::ok)control(AppRegister,path);}
        else if(rc==FileDialogError)status=apiError(error);
        windowInfo(win.handle,win);
    }
    void command(unsigned i){
        if(i==0&&details.available)control(AppLaunchRegistered,highlighted);
        else if(i==1)browse();else if(i==2&&selected>=Builtins)control(AppUnregister,highlighted);
        else if(i==3&&details.available)control(AppCreateShortcut,highlighted);
        else if(i==4&&details.available&&details.extensions[0]){if(confirm)control(AppSetDefaults,highlighted);else confirm=true;}
    }
    void key(unsigned k){if(k==K_SCROLL_UP||k==K_SCROLL_DOWN)log(k==K_SCROLL_UP?"APP SCROLL UP\r\n":"APP SCROLL DOWN\r\n");if(scrollInput(k,Pointer{}))return;
        if(!management){
            const auto layout=grid();
            switch(k){case K_START:case K_ESC:closed=true;break;case K_F2:switchView(true);break;
            case K_ENTER:command(0);break;case K_F5:read();break;
            case K_LEFT:if(selected)select(selected-1);break;case K_RIGHT:if(selected+1<count)select(selected+1);break;
            case K_UP:select(layout.vertical(selected,-1));break;case K_DOWN:select(layout.vertical(selected,1));break;
            case K_HOME:select(0);break;case K_END:select(count-1);break;
            case K_PAGEUP:select(layout.vertical(selected,-int(layout.rows)));break;
            case K_PAGEDOWN:select(layout.vertical(selected,int(layout.rows)));break;}
            return;
        }
        if(confirm){if(k==K_ENTER)command(4);else if(k==K_ESC)confirm=false;return;}
        switch(k){case K_ESC:closed=true;break;case K_ENTER:command(0);break;case K_F2:command(1);break;case K_DELETE:command(2);break;case K_F3:command(3);break;case K_F4:command(4);break;case K_F5:read();break;
        case K_UP:if(selected)select(selected-1);break;case K_DOWN:if(selected+1<count)select(selected+1);break;case K_HOME:select(0);break;case K_END:select(count-1);break;
        case K_PAGEUP:select(selected>visible()?selected-visible():0);break;case K_PAGEDOWN:select(selected+visible()<count?selected+visible():count-1);break;}
    }
    void pointer(const WindowEvent& e){Pointer p{};p.x=e.x;p.y=e.y;p.pressed=e.pressed;p.buttons=e.buttons;clicks.observe(p);if(scrollInput(K_POINTER,p))return;if(!(p.pressed&1))return;
        if(!management){
            const auto layout=grid();
            if(manageButton().contains(p.x,p.y)){switchView(true);return;}
            if(layout.totalRows>layout.rows&&prevButton().contains(p.x,p.y)){key(K_PAGEUP);return;}
            if(layout.totalRows>layout.rows&&nextButton().contains(p.x,p.y)){key(K_PAGEDOWN);return;}
            const unsigned i=layout.hit(p.x,p.y,tileTop);
            if(i<count){select(i);if(details.available)command(0);else status="Application unavailable";}
            return;
        }
        if(GdiRect{w()-104,4,96,23}.contains(p.x,p.y)){switchView(false);return;}
        for(unsigned i=0;i<5;++i)if(button(i).contains(p.x,p.y)){command(i);return;}
        if(p.y>=31&&p.y<31+int(visible())*34){unsigned n=top+unsigned(p.y-31)/34;if(n<count){select(n);if(clicks.press(n,p,ticks()))command(0);}}
    }
    // The two scanlines below a tile lie in the inter-row gutter. Recreate
    // their gradient exactly without repainting or re-querying the registry.
    bool feedback(int old=-1){
        const auto layout=grid();
        if(surfaceAcquire(win.handle,surface)!=Ok || surface.width!=win.width || surface.height!=win.height)return false;
        const GdiSurface target{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};
        if(!gdi.surface(&target))return false;
        const auto mark=[&](int i,unsigned alpha){
            if(i<0 || unsigned(i)>=count)return;
            const auto row=layout.row(i);
            if(row<tileTop || row-tileTop>=layout.rows)return;
            const auto t=layout.tile(row,layout.col(i),tileTop);
            const bool light=app::theme::aurora();
            for(int j=1;j<=2;++j){
                const int y=t.y+t.h+j;
                const auto base=app::theme::gradientColor(light?0xd8dce6:0xf2f7fa,light?0xcbd2dc:0xe3eef4,y,h());
                gdi.draw.fill(t.x+5,y,t.w-10,1,gdi_mix(base,app::theme::SelectedRowBar,alpha));
            }
        };
        if(old!=pulse.mark)mark(old,0);
        mark(pulse.mark,pulse.opacity(ticks(),app::theme::decor->ease));
        GdiRect dirty{};
        return !gdi.damage(&dirty) || surfaceSubmit(win.handle,surface,dirty)==Ok;
    }
    void run(){
        read();log("APP MENU READY\r\n");
        bool dirty=true;
        uint32_t frame=0;
        while(!closed&&!stopRequested()){
            if(dirty){
                pulse={};
                if(!paint())break;
                dirty=false;
            }
            WindowEvent e{};
            uint32_t wait=WindowForever;
            if(pulse.timing.active()){
                const auto now=ticks();
                if(int32_t(now-frame)>=0){
                    if(!feedback()){pulse={};dirty=true;continue;}
                    frame=now+2;
                }
                if(pulse.timing.active())wait=frame-now;
            }
            const auto rc=windowEvent(win.handle,e,wait);
            if(rc==Timeout)continue;
            if(rc!=Ok || e.kind==WinClose)break;
            if(!management && (e.kind==WinDismissPopup || (e.kind==WinFocus && !e.info.focused)))break;
            if(e.kind==WinResize || e.kind==WinInputReset){scroll.dragging=false;if(windowInfo(win.handle,win)!=Ok)break;dirty=true;}
            else if(e.kind==WinKey){key(e.key);dirty=true;}
            else if(e.kind==WinPointer){
                const bool captured=scroll.dragging;
                pointer(e);dirty=e.pressed!=0 || captured || scroll.dragging;
                if(app::theme::decor && !management && !dirty && !closed){
                    const auto index=grid().hit(e.x,e.y,tileTop);
                    const int old=pulse.timing.active()?pulse.mark:-1;
                    if(pulse.point(index<count?int(index):-1,false,ticks())){
                        if(!feedback(old))dirty=true;
                        frame=ticks()+2;
                    }
                }
            }
        }
    }
};
}
extern "C" void app_main(unsigned){
    Launcher a;uint8_t atlas[SurfaceFontBytes];
    if(!openGdi(nullptr,a.gdi) || !openGui(a.gdi.draw,nullptr,a.gui))exit(1);
    if(!app::theme::decor && (invoke(Call::SurfaceFont,address(atlas))!=Ok || !a.gdi.fontRows(atlas,sizeof atlas)))exit(1);
    auto rc=windowCreate("Applications",620,340,a.win);
    if(rc!=Ok)rc=windowCreate("Applications",420,320,a.win);
    if(rc!=Ok)exit(2);
    a.run();exit();
}
