#pragma once
#include "apps/file_properties_scan.hpp"
#include "apps/association_display.hpp"
#include "apps/text.hpp"

namespace os::properties {
template<class Window> class Dialog {
    using Kind=user::ModalKind;
    Window& v;const user::ModalRequest& q;user::ModalResponse& out;
    Path path{},parent{},target{};user::FileDetails f{};
    FolderScan scan;ModuleHeader header{};user::ApplicationMetadataResult meta{};
    char link[PathCapacity]{};unsigned length{},cursor{},top{},tab{};
    bool directory{},shortcut{},moduleFile{},moduleValid{},writable{},validTarget{},all{},dirty{};
    uint32_t error{};const char* notice=nullptr;uint32_t lastDraw{};
    static constexpr uint32_t Ink=0x253b50,Muted=0x526b80,Background=0xf3f7fa,Accent=0x43cab6;
    int width()const{return int(v.win.width);}int height()const{return int(v.win.height);}
    unsigned rows()const{int n=(height()-86)/24;return n>1?unsigned(n):1;}
    GdiRect button(unsigned i)const{int w=width()/3-9;return {6+int(i)*(w+5),height()-32,w,26};}
    GdiRect tabRect(unsigned i)const{return {10+int(i)*116,8,112,24};}
    const char* result(uint32_t rc)const{return rc<=uint32_t(Error::outOfMemory)?message(Error(rc)):user::apiError(rc);}
    void initial(){
        scan.reset();directory=shortcut=moduleFile=moduleValid=writable=validTarget=all=dirty=false;length=cursor=0;link[0]=0;meta={};header={};target={};
        error=uint32_t(Path::parse(q.path,path));if(!error)error=user::fileDetails(path,f);
        if(error)return;
        directory=(f.info.flags&user::Directory)!=0;
        if(path.child("..",parent)!=Error::ok)parent=path;
        shortcut=!directory && user::isShortcut(path);
        moduleFile=!directory && (app::file_open::executable(path.name()) || app::file_open::extension(path.name(),".LIB") || app::file_open::extension(path.name(),".DRV"));
        if(directory)scan.start(path);
        if(shortcut){char data[LinkCapacity];uint32_t got=0;
            if(user::propertyRead(path,data,sizeof data,got)==user::Ok && linkTarget(data,got,target)){
                user::FileDetails t{};validTarget=user::fileDetails(target,t)==user::Ok;
                user::modalCopy(link,sizeof link,target.text());length=cursor=unsigned(strlen(link));
            }
            writable=q.name[0]=='1' && user::editableShortcut(path,f.info);
            user::log(validTarget?"PROPERTIES SHORTCUT TARGET\r\n":"PROPERTIES SHORTCUT BROKEN\r\n");
        }
        if(moduleFile){uint8_t data[44];uint32_t got=0;
            moduleValid=user::propertyRead(path,data,sizeof data,got)==user::Ok && moduleHeader(data,got,f.info.size,header);
            if(moduleValid){const user::ApplicationMetadataRequest m{user::address(path.text()),user::address(&meta)};user::invoke(user::Call::ApplicationMetadata,user::address(&m));user::log("PROPERTIES MODULE HEADER\r\n");}
        }
    }
    const char* type()const{
        if(path.root())return "Disk volume";if(directory)return "File folder";if(shortcut)return "Shortcut (.lnk)";
        if(app::file_open::executable(path.name()))return "Application (.app)";
        if(app::file_open::extension(path.name(),".LIB"))return "Library (.lib)";
        if(app::file_open::extension(path.name(),".DRV"))return "Device driver (.drv)";
        if(app::file_open::image(path.name()))return "Image file";if(app::file_open::text(path.name()))return "Text file";return "File";
    }
    void row(unsigned i,const char* title,const char* value){
        if(i<top || i-top>=rows())return;auto& g=v.gdi.draw;const int y=39+int(i-top)*24;
        g.fill(10,y,width()-20,23,(i&1)?0xe6edf2:0xffffff);
        const int labelWidth=width()>440?128:100;g.label(16,y+5,labelWidth-8,Muted,title);g.label(16+labelWidth,y+5,width()-labelWidth-34,Ink,value);
    }
    void general(){
        char sizeText[64],d[32],counts[64],attributes[60];unsigned n=0;
        row(n++,"Name",path.root()?path.text():f.info.name);row(n++,"Type",type());row(n++,"Location",parent.text());
        size(directory?scan.bytes:f.info.size,sizeText);row(n++,directory&&scan.active()?"Size so far":directory&&scan.result?"Partial size":"Size",sizeText);
        if(directory){auto* p=number(counts,scan.files);p=add(p," files, ");p=number(p,scan.folders);add(p," folders");row(n++,"Contains",counts);}
        date(f.created,true,d);row(n++,"Created",d);date(f.modified,true,d);row(n++,"Modified",d);date(f.accessed,f.accessTime!=0,d);row(n++,"Accessed",d);
        char* a=attributes;*a=0;if(f.info.flags&user::ReadOnly)a=add(a,"Read-only  ");if(f.info.flags&user::Hidden)a=add(a,"Hidden  ");if(f.info.flags&user::System)a=add(a,"System  ");if(f.info.flags&user::Archive)a=add(a,"Archive");if(!*attributes)add(a,"None");row(n++,"Attributes",attributes);
    }
    void module(){
        if(!moduleValid){row(0,"Format","Unrecognized or invalid OSM1 header");return;}
        char text[64];row(0,"Format","OSM1 (header inspection)");row(1,"Role",header.role==1?"Driver":header.role==2?"Program":header.role==3?"Panel":"Library");
        row(2,"Architecture",header.machine==0x14c?"x86 (32-bit)":"Unknown");number(text,header.abi);row(3,"Module ABI",text);number(text,header.id);row(4,"Module ID",text);
        size(header.bytes,text);row(5,"Image size",text);number(text,header.fixups);row(6,"Relocations",text);row(7,"Compatibility",header.abi==os::module::Abi?"Current module ABI":"Different module ABI");row(8,"Application",meta.name[0]?meta.name:"Not declared");
    }
    void shortcutPage(){
        auto& g=v.gdi.draw;row(0,"Target status",dirty?"Unsaved target":validTarget?"Available":"Missing or invalid target");
        g.caption(16,72,width()-32,Muted,"Target path");
        const GdiRect field{16,94,width()-32,29};g.paint(field,0xffffff);g.fill(field.x,field.y,field.w,1,writable?Accent:Muted);
        unsigned at=0;const unsigned max=unsigned(field.w>20?(field.w-12)/8:1);
        if(cursor>max){at=cursor-max;while(at<length && (uint8_t(link[at])&0xc0)==0x80)++at;}
        g.label(field.x+6,field.y+7,field.w-12,Ink,link+at);
        if(writable && all)g.fill(field.x+5,field.y+field.h-3,field.w-10,2,Accent);
        g.label(16,136,width()-32,Muted,writable?"Edit target, or Browse to choose an existing file.":"This shortcut cannot be edited by the caller.");
        g.label(16,158,width()-32,Muted,"For a folder, enter its full absolute path.");
    }
    bool draw(){
        if(!v.acquire())return false;auto& g=v.gdi.draw;g.fill(0,0,width(),height(),Background);
        v.gui.ui.button(tabRect(0),"General",true);if(shortcut||moduleFile)v.gui.ui.button(tabRect(1),shortcut?"Shortcut":"Module",true);
        const auto t=tabRect(tab);g.fill(t.x,t.y+t.h-2,t.w,2,Accent);
        if(error)row(0,"Unavailable",result(error));else if(!tab)general();else if(moduleFile)module();else shortcutPage();
        const char* status=notice?notice:scan.active()?"Calculating folder size...":directory&&scan.result?"Partial result. Folder changed or scan failed. F5 retry.":directory?"Folder scan complete":top?"Scroll with Up / Down":"";
        g.label(12,height()-49,width()-24,scan.result?0xa03540:Muted,status);
        v.gui.ui.button(button(0),tab&&shortcut?"Browse F3":"Refresh F5",!error && (!(tab&&shortcut)||writable));
        v.gui.ui.button(button(1),"Apply",tab&&shortcut&&writable&&dirty);v.gui.ui.button(button(2),"Close Esc",true);
        lastDraw=user::ticks();return v.present();
    }
    void selectTab(unsigned t){tab=t;top=0;notice=nullptr;}
    void refresh(){if(dirty){notice="Apply or close to discard edited target";return;}error=0;notice=nullptr;selectTab(0);initial();}
    void browse(){
        if(!writable)return;user::FileDialogResult r{};user::FileDialogRequest req{user::FileOpen,parent.text(),nullptr,"All files (*.*)",nullptr};
        const int rc=user::windowFileDialog(v.gui,v.gdi,v.win,v.surface,req,r);
        if(rc==user::FileDialogAccept){user::modalCopy(link,sizeof link,r.path);cursor=length=unsigned(strlen(link));dirty=true;all=false;notice=nullptr;}
        else if(rc==user::FileDialogClosed || rc==user::FileDialogPower){out.status=user::FileDialogCancel;closed=true;}
        else if(rc==user::FileDialogError)notice="Cannot open file browser";
    }
    bool closed{};
    bool apply(){
        if(!tab||!shortcut||!writable||!dirty)return false;Path p;user::FileDetails t{};
        if(Path::parse(link,p)!=Error::ok || p.root() || user::isShortcut(p)){notice="Enter an absolute file or folder path (not another shortcut)";return false;}
        const auto rc=user::fileDetails(p,t);if(rc!=user::Ok){notice=result(rc);return false;}
        user::modalCopy(out.path,sizeof out.path,p.text());out.status=user::FileDialogAccept;return true;
    }
    unsigned prev(unsigned n)const{if(n){--n;while(n&&(uint8_t(link[n])&0xc0)==0x80)--n;}return n;}
    unsigned next(unsigned n)const{if(n<length){++n;while(n<length&&(uint8_t(link[n])&0xc0)==0x80)++n;}return n;}
    void erase(unsigned a,unsigned b){for(unsigned i=b;i<=length;++i)link[a+i-b]=link[i];length-=b-a;cursor=a;dirty=true;all=false;}
    void edit(unsigned key){
        if(key==K_SELECT_ALL){all=true;return;}if(key==K_HOME){cursor=0;all=false;return;}if(key==K_END){cursor=length;all=false;return;}if(key==K_LEFT){cursor=prev(cursor);all=false;return;}if(key==K_RIGHT){cursor=next(cursor);all=false;return;}
        if(key==K_BACK || key==K_DELETE){if(all)erase(0,length);else if(key==K_BACK && cursor)erase(prev(cursor),cursor);else if(key==K_DELETE && cursor<length)erase(cursor,next(cursor));return;}
        if(key>=32&&key<127 && (all||length+1<sizeof link)){if(all)erase(0,length);for(unsigned i=length+1;i>cursor;--i)link[i]=link[i-1];link[cursor++]=char(key);++length;dirty=true;notice=nullptr;}
    }
    void completed(){char text[128];auto* p=add(text,"PROPERTIES FOLDER bytes=");p=number(p,scan.bytes);p=add(p," files=");p=number(p,scan.files);p=add(p," folders=");p=number(p,scan.folders);add(p,"\r\n");if(scan.result)user::log("PROPERTIES SCAN INCOMPLETE\r\n");else user::log(text);}
public:
    Dialog(Window& window,const user::ModalRequest& request,user::ModalResponse& response):v(window),q(request),out(response){}
    void run(){
        out.status=user::FileDialogCancel;initial();user::log("FILE PROPERTIES READY\r\n");
        if(!draw()){out.status=user::FileDialogError;return;}
        for(;;){
            const bool scanning=scan.active();user::WindowEvent e{};
            const auto rc=user::windowEvent(v.win.handle,e,scanning?1:user::WindowForever);
            if(rc==user::Ok){
                if(e.kind==user::WinClose)return;
                if(e.kind==user::WinResize||e.kind==user::WinInputReset){if(user::windowInfo(v.win.handle,v.win)!=user::Ok)return;}
                else if(e.kind==user::WinKey){const auto k=e.key;
                    if(k==K_ESC)return;if(k==K_TAB&&(shortcut||moduleFile))selectTab(1-tab);
                    else if(k==K_F5)refresh();else if(k==K_F3&&tab&&shortcut)browse();else if(k==K_ENTER){if(apply())return;}
                    else if(k==K_F2&&shortcut&&writable){selectTab(1);all=true;}
                    else if(tab&&shortcut&&writable)edit(k);
                    else if(k==K_UP&&top)--top;else if(k==K_DOWN&&top+rows()<10)++top;
                }else if(e.kind==user::WinPointer&&(e.pressed&1)){
                    if(tabRect(0).contains(e.x,e.y))selectTab(0);else if((shortcut||moduleFile)&&tabRect(1).contains(e.x,e.y))selectTab(1);
                    else if(button(2).contains(e.x,e.y))return;else if(button(1).contains(e.x,e.y)){if(apply())return;}
                    else if(button(0).contains(e.x,e.y)){if(tab&&shortcut)browse();else refresh();}
                    else if(tab&&shortcut&&writable&&e.y>=94&&e.y<123)cursor=length;
                }
                if(closed)return;if(!draw()){out.status=user::FileDialogError;return;}
            }else if(rc!=user::Empty&&rc!=user::Timeout)return;
            if(scan.active()){
                scan.step();if(!scan.active()){completed();if(!draw())return;}
                else if(user::ticks()-lastDraw>=10 && !draw())return;
                user::yield();
            }
        }
    }
};
}
