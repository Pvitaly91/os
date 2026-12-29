#include "apps/app_registry_api.hpp"
#include "apps/user_libraries.hpp"
#include "apps/file_dialog_api.hpp"
#include "apps/app_icons.hpp"
#include "apps/double_click.hpp"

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
#define APP_PATH_DRIVERS(name)
#define OS_MODULE(value,symbol,name,role,address,folder) APP_PATH_##folder(name)
#include "core/modules.def"
#undef OS_MODULE
};
constexpr unsigned Builtins=sizeof builtinPaths/sizeof builtinPaths[0];
struct Launcher {
    UserGdi gdi{};UserGui gui{};WindowInfo win{};SurfaceView surface{};
    AppRegistrySnapshot registry{};AppDetails details{};Path highlighted{};
    unsigned count{},selected{},top{};bool closed=false,confirm=false;
    const char* status="Choose an application or register a portable .app.";
    app::DoubleClick clicks{};
    bool at(unsigned index,Path& out){
        if(index<Builtins)return Path::parse(builtinPaths[index],out)==Error::ok;
        const char* pos=registry.text+10;unsigned i=Builtins;while(*pos){Path p;if(!app::registry::next(pos,p))return false;if(i++==index){out=p;return true;}}return false;
    }
    void read(){
        if(registryRead(registry)!=Ok||!app::registry::valid(registry.text)){registry={};memcpy(registry.text,"Version=1\n",11);status="Cannot read application registry";}
        count=Builtins;const char* pos=registry.text+10;while(*pos){Path p;if(!app::registry::next(pos,p))break;++count;}
        if(selected>=count)selected=count-1;select(selected);
    }
    void select(unsigned i){selected=i;confirm=false;details={};details.art=-1;highlighted={};if(at(i,highlighted))registryDetails(highlighted,details);}
    int w()const{return int(win.width);}int h()const{return int(win.height);}
    unsigned visible()const{int n=(h()-160)/34;return n>0?unsigned(n):1;}
    GdiRect button(unsigned i)const{int a=w()-16;return {8+int(i)*a/5,h()-31,int(i+1)*a/5-int(i)*a/5-4,25};}
    void label(int x,int y,int width,const char* value,uint32_t color=0x253b50){if(width>0)gdi.draw.label(x,y,width,color,value);}
    bool paint(){
        if(surfaceAcquire(win.handle,surface)!=Ok)return false;
        const GdiSurface target{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};if(!gdi.surface(&target))return false;
        auto& g=gdi.draw;g.fill(0,0,w(),h(),0xf3f7fa);g.fill(0,0,w(),2,0x43cab6);
        label(10,9,w()-20,"Applications  /  Registered and portable");
        const unsigned page=visible();if(selected<top)top=selected;if(selected>=top+page)top=selected-page+1;
        for(unsigned j=top;j<count&&j-top<page;++j){Path path;if(!at(j,path))break;AppDetails item{};item.art=-1;
            if(j==selected)item=details;else registryDetails(path,item);
            const int y=31+int(j-top)*34;g.fill(8,y,w()-16,33,j==selected?0xc0dde9:j&1?0xe4ecf1:0xffffff);
            app::icons::application(g.fill,13,y+4,module::presentedIcon(module::Id::External,item.art),24);
            label(44,y+2,w()-60,item.name[0]?item.name:path.name(),item.available?0x253b50:0x82909b);
            label(44,y+17,w()-60,item.available?path.text():"Unavailable - drive or file missing",0x526b80);
        }
        const int info=h()-126;g.fill(8,info,w()-16,74,0xe4ecf1);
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
    void key(unsigned k){
        if(confirm){if(k==K_ENTER)command(4);else if(k==K_ESC)confirm=false;return;}
        switch(k){case K_ESC:closed=true;break;case K_ENTER:command(0);break;case K_F2:command(1);break;case K_DELETE:command(2);break;case K_F3:command(3);break;case K_F4:command(4);break;case K_F5:read();break;
        case K_UP:if(selected)select(selected-1);break;case K_DOWN:if(selected+1<count)select(selected+1);break;case K_HOME:select(0);break;case K_END:select(count-1);break;
        case K_PAGEUP:select(selected>visible()?selected-visible():0);break;case K_PAGEDOWN:select(selected+visible()<count?selected+visible():count-1);break;}
    }
    void pointer(const WindowEvent& e){Pointer p{};p.x=e.x;p.y=e.y;p.pressed=e.pressed;p.buttons=e.buttons;clicks.observe(p);if(!(p.pressed&1))return;
        for(unsigned i=0;i<5;++i)if(button(i).contains(p.x,p.y)){command(i);return;}
        if(p.y>=31&&p.y<31+int(visible())*34){unsigned n=top+unsigned(p.y-31)/34;if(n<count){select(n);if(clicks.press(n,p,ticks()))command(0);}}
    }
    void run(){read();log("APP MENU READY\r\n");bool dirty=true;while(!closed&&!stopRequested()){if(dirty&&!paint())break;dirty=false;WindowEvent e{};if(windowEvent(win.handle,e,WindowForever)!=Ok)break;
        if(e.kind==WinClose)break;if(e.kind==WinResize||e.kind==WinInputReset){if(windowInfo(win.handle,win)!=Ok)break;dirty=true;}
        else if(e.kind==WinKey){key(e.key);dirty=true;}else if(e.kind==WinPointer){pointer(e);dirty=e.pressed!=0;}
    }}
};
}
extern "C" void app_main(unsigned){Launcher a;uint8_t atlas[SurfaceFontBytes];if(!openGdi(nullptr,a.gdi)||!openGui(a.gdi.draw,nullptr,a.gui)||invoke(Call::SurfaceFont,address(atlas))!=Ok||!a.gdi.fontRows(atlas,sizeof atlas))exit(1);
    auto rc=windowCreate("Applications",690,440,a.win);if(rc!=Ok)rc=windowCreate("Applications",420,320,a.win);if(rc!=Ok)exit(2);a.run();exit();}
