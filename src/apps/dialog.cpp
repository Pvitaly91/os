#include "apps/user_libraries.hpp"
#include "apps/file_dialog_api.hpp"
#include "apps/app_icons.hpp"
#include "core/associations.hpp"
#include "apps/double_click.hpp"
#include "apps/association_display.hpp"
#include "apps/file_properties_dialog.hpp"
#include "apps/file_search_view.hpp"
#include "apps/app_registry_api.hpp"

namespace {
using namespace os;
using namespace os::user;
namespace association=os::app::associations;
struct DialogWindow {
    UserGdi gdi{};UserGui gui{};WindowInfo win{};SurfaceView surface{};
    bool acquire(){
        if(surfaceAcquire(win.handle,surface)!=Ok)return false;
        GdiSurface target{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};
        return gdi.surface(&target)!=0;
    }
    bool present(){return surfaceSubmit(win.handle,surface,{0,0,int(win.width),int(win.height)})==Ok;}
};
struct OpenWith {
    DialogWindow& v;const ModalRequest& q;ModalResponse& out;
    char apps[48][association::TargetSize]{};
    unsigned count=0,selected=0,top=0;bool canRemember=false;
    const char* status=nullptr;
    app::DoubleClick clicks{};
    bool configuring()const{return q.kind==ModalChooseApplication;}
    void add(const char* path) {
        if(count==48||!association::validTarget(path))return;
        for(unsigned i=0;i<count;++i)if(app::file_open::same(apps[i],path))return;
        FileInfo f{};if(dialogStat(path,&f)!=Ok || (f.flags&Directory))return;
        modalCopy(apps[count++],association::TargetSize,path);
    }
    void scan(){
        add(association::Editor);
        // Registered handlers are available even if they have been relocated.
        AssociationSnapshot snapshot{};
        if(invoke(Call::AssociationRead,address(&snapshot))==Ok){
            association::Catalog catalog;if(catalog.parse(snapshot.text))for(unsigned i=0;i<catalog.count;++i){
                char key[association::KeySize],app[association::TargetSize];catalog.get(snapshot.text,i,key,app);add(app);
            }
        }
        AppRegistrySnapshot registered{};
        if(registryRead(registered)==Ok && app::registry::valid(registered.text)){
            const char* pos=registered.text+10;while(*pos&&count<48){Path p;if(!app::registry::next(pos,p))break;add(p.text());}
        }
        // Conventional application directories on every mounted drive; other
        // locations remain reachable through Browse (no recursive disk scan).
        const uint32_t mask=dialogDrives();
        if(mask<=0x03ffffff)for(unsigned i=0;i<26;++i)if(mask&(1u<<i)){
            char dir[]={char('A'+i),':','\\','A','p','p','s',0};Path folder;if(Path::parse(dir,folder)!=Error::ok)continue;
            uint32_t first=0;
            do{
                FileInfo rows[MaxEntries];ListResult page{};
                if(dialogList(folder.text(),first,rows,MaxEntries,&page)!=Ok || page.count>MaxEntries ||
                   (page.next!=Invalid && page.next<=first))break;
                for(unsigned n=0;n<page.count;++n)if(!(rows[n].flags&Directory)&&app::file_open::executable(rows[n].name)){
                    Path p;if(folder.child(rows[n].name,p)==Error::ok)add(p.text());
                }
                first=page.next;
            }while(first!=Invalid && count<48);
        }
        Path doc;char key[association::KeySize];canRemember=Path::parse(q.path,doc)==Error::ok && association::keyFor(doc.name(),key);
        if(configuring()&&q.name[0]){add(q.name);for(unsigned i=0;i<count;++i)if(app::file_open::same(apps[i],q.name)){selected=i;break;}}
    }
    int visible()const{int n=(int(v.win.height)-136)/44;return n>0?n:1;}
    GdiRect row(unsigned i)const{return {10,64+int(i-top)*44,int(v.win.width)-20,42};}
    GdiRect button(unsigned i)const{
        int w=configuring()?(int(v.win.width)-22)/3:(int(v.win.width)-26)/4;
        if(configuring()&&i==3)i=2;
        return {7+int(i)*(w+4),int(v.win.height)-33,w,26};
    }
    bool draw(){
        if(!v.acquire())return false;
        auto& g=v.gdi.draw;const int w=int(v.win.width),h=int(v.win.height);
        g.fill(0,0,w,h,0xf4f7fa);g.fill(0,0,w,2,0x55d6c4);
        g.caption(10,10,w-20,0x253b50,"Choose an application");
        g.label(10,31,w-20,0x526b80,q.path);
        g.label(10,49,w-20,0x526b80,"Available programs");
        const unsigned per=unsigned(visible());if(selected<top)top=selected;if(selected>=top+per)top=selected-per+1;
        for(unsigned i=top;i<count && i<top+per;++i){
            auto r=row(i);g.paint(r,i==selected?0xc0dde9:0xffffff);
            Path p;if(Path::parse(apps[i],p)!=Error::ok)continue;
            ApplicationMetadataResult meta{};
            const char* title=app::association_display::name(p,meta);
            app::association_display::icon(g.fill,r.x+6,r.y+7,meta,28);
            g.caption(r.x+42,r.y+4,r.w-48,0x253b50,title);
            g.label(r.x+42,r.y+21,r.w-48,0x526b80,p.text());
        }
        if(!count)g.label(10,82,w-20,0x526b80,"Browse to select an application.");
        const char* labels[]={"Browse F3",configuring()?"Select Enter":"Once Enter","Always F2","Cancel"};
        for(unsigned i=0;i<4;++i)if(!configuring()||i!=2)v.gui.ui.button(button(i),labels[i],i==0||i==3||(count && (i!=2||canRemember)));
        g.caption(10,h-53,w-20,status?0xa03540:0x526b80,status?status:configuring()?"Choose the new default application":"Choose a program, then Once or Always");
        return v.present();
    }
    bool accept(bool remember){
        if(!count || (remember&&!canRemember))return false;
        modalCopy(out.path,sizeof out.path,apps[selected]);out.status=FileDialogAccept;out.option=remember;return true;
    }
    bool browse(){
        FileDialogRequest req{FileOpen,"C:\\",nullptr,"Applications (*.app)","app"};
        FileDialogResult r{};const int rc=windowFileDialog(v.gui,v.gdi,v.win,v.surface,req,r);
        if(rc==FileDialogClosed || rc==FileDialogPower){out.status=FileDialogCancel;return false;}
        if(rc==FileDialogError){status="Cannot display file browser";return true;}
        if(rc==FileDialogAccept){
            if(!association::validTarget(r.path)){status="Choose Editor or a portable .app file";return true;}
            add(r.path);
            for(unsigned i=0;i<count;++i)if(app::file_open::same(apps[i],r.path)){selected=i;status=nullptr;return true;}
            status="Application unavailable or list is full";
        }
        return true;
    }
    void run(){
        out.status=FileDialogError;scan();
        for(;;){
            if(!draw())return;
            for(;;){
                WindowEvent e{};if(windowEvent(v.win.handle,e)!=Ok)return;
                if(e.kind==WinClose){out.status=FileDialogCancel;return;}
                if((e.kind==WinResize || e.kind==WinInputReset)){if(windowInfo(v.win.handle,v.win)!=Ok)return;clicks.reset();break;}
                if(e.kind==WinKey){
                    if(e.key==K_ESC){out.status=FileDialogCancel;return;}
                    if(e.key==K_ENTER && accept(false))return;
                    if(!configuring()&&e.key==K_F2 && accept(true))return;
                    if(e.key==K_F3){if(!browse())return;break;}
                    if(e.key==K_UP&&selected)--selected;
                    else if(e.key==K_DOWN&&selected+1<count)++selected;
                    else if(e.key==K_PAGEUP)selected=selected>unsigned(visible())?selected-unsigned(visible()):0;
                    else if(e.key==K_PAGEDOWN&&count){selected+=unsigned(visible());if(selected>=count)selected=count-1;}
                    else continue;
                    clicks.reset();break;
                }
                if(e.kind!=WinPointer)continue;
                Pointer p{};p.x=e.x;p.y=e.y;p.buttons=e.buttons;p.pressed=e.pressed;clicks.observe(p);
                if(!(p.pressed&1))continue;
                if(button(3).contains(p.x,p.y)){out.status=FileDialogCancel;return;}
                if(button(0).contains(p.x,p.y)){if(!browse())return;break;}
                if(button(1).contains(p.x,p.y)){if(accept(false))return;break;}
                if(!configuring()&&button(2).contains(p.x,p.y)){if(accept(true))return;break;}
                for(unsigned i=top;i<count && i<top+unsigned(visible());++i)if(row(i).contains(p.x,p.y)){
                    bool twice=clicks.press(i,p,dialogTicks());selected=i;if(twice&&accept(false))return;break;
                }
                break;
            }
        }
    }
};
}
extern "C" void app_main(unsigned){
    ModalRequest q{};ModalResponse result{};
    DialogWindow v;uint8_t atlas[SurfaceFontBytes];
    if(invoke(Call::ModalRead,address(&q))!=Ok || !openGdi(nullptr,v.gdi) || !openGui(v.gdi.draw,nullptr,v.gui) ||
       invoke(Call::SurfaceFont,address(atlas))!=Ok || !v.gdi.fontRows(atlas,sizeof atlas))exit(1);
    const bool application=q.kind==ModalOpenWith||q.kind==ModalChooseApplication;
    const bool properties=q.kind==ModalProperties;
    unsigned w=properties?560:application?480:620,h=properties?368:application?350:380;
    if(w>q.width-20)w=q.width-20;if(h>q.height-70)h=q.height-70;
    if(windowCreate(properties?"File properties":q.kind==ModalChooseApplication?"Default application":q.kind==ModalOpenWith?"Open with":q.kind==ModalSave?"Save file":"Open file",w,h,v.win)!=Ok)exit(2);
    if(properties){os::properties::Dialog<DialogWindow> dialog{v,q,result};dialog.run();}
    else if(application){log(q.kind==ModalChooseApplication?"APPLICATION CHOOSER READY\r\n":"OPEN WITH READY\r\n");OpenWith dialog{v,q,result};dialog.run();}
    else{
        log("FILE DIALOG WINDOW READY\r\n");
        FileDialogSearchState searchState{};
        FileDialogRequest request{(q.kind==ModalSave?FileSave:FileOpen)|FileDialogSearchEnabled,q.path[0]?q.path:nullptr,q.name[0]?q.name:nullptr,
            q.filter[0]?q.filter:nullptr,q.extensions[0]?q.extensions:nullptr,&searchState};
        FileDialogResult r{};
        for(;;){
            result.status=windowFileDialog(v.gui,v.gdi,v.win,v.surface,request,r);
            if(result.status!=FileDialogSearch)break;
            Path selected;bool chosen=false,ownerClosed=false;
            {os::search::SearchView<DialogWindow> search{v,searchState.directory,searchState.filtered?request.extensions:nullptr,true,selected};
             chosen=search.run();ownerClosed=search.ownerClosed();}
            if(ownerClosed){result.status=FileDialogCancel;break;}
            if(chosen){
                FileDetails f{};if(fileDetails(selected,f)==Ok){
                    Path folder=selected;
                    if(!(f.info.flags&Directory)&&selected.child("..",folder)==Error::ok)modalCopy(searchState.name,sizeof searchState.name,selected.name());
                    modalCopy(searchState.directory,sizeof searchState.directory,folder.text());
                    log("SEARCH DIALOG SELECT\r\n");
                }
            }
            // Return to the usual chooser; normal filter/overwrite validation
            // remains authoritative even if the search matched a changed file.
        }
        result.option=r.replace;modalCopy(result.path,sizeof result.path,r.path);
    }
    invoke(Call::ModalReply,address(&result));exit();
}
