#include "apps/user_libraries.hpp"
#include "apps/system_memory.hpp"
#include "apps/file_dialog_api.hpp"
#include "apps/file_open.hpp"
#include "apps/context_menu_api.hpp"
#include "apps/drag_drop_api.hpp"
#include "apps/format_file.hpp"
#include "apps/format_library.hpp"
#include "core/format_images.hpp"
#include "core/file_search.hpp"

namespace {
using namespace os;
using namespace os::user;
using format::Heap;
using format::Image;
SystemMemoryAdapter systemMemory{};
void* photoAllocate(uint32_t bytes){return systemMemory.allocate(bytes);}
int photoRelease(void* p){return systemMemory.release(p);}
const Heap heap{photoAllocate,photoRelease};
void copyText(char* out,const char* in,unsigned cap){unsigned i=0;while(i+1<cap && in[i]){out[i]=in[i];++i;}out[i]=0;}
void number(char*& p,unsigned v){char b[12];unsigned n=0;do{b[n++]=char('0'+v%10);v/=10;}while(v);while(n)*p++=b[--n];*p=0;}
struct Viewer {
    WindowInfo win{};
    SurfaceView surface{};
    UserGdi gdi{};
    UserGui gui{};
    Image image{};
    uint8_t* vectorData=nullptr;
    uint32_t vectorBytes=0,nativeW=0,nativeH=0,attemptW=0,attemptH=0;
    Path file;
    menu::State context{};
    clipboard::Api clipboardApi{};
    menu::ClipboardCommands commands{};
    menu::ClipboardHistoryMenu history{};

    const char* status="Choose a photo";
    bool fit=true,closing=false;
    int panX=0,panY=0;
    GdiRect button(unsigned i)const{
        // Four compact toolbar buttons fit even the smallest supported window.
        int w=(int(win.width)-20)/4;return {5+int(i)*(w+3),5,w,26};
    }
    bool acquire(){
        if(surfaceAcquire(win.handle,surface)!=Ok)return false;
        const GdiSurface s{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};
        return surface.width==win.width && surface.height==win.height && gdi.surface(&s);
    }
    static void fitted(unsigned& w,unsigned& h,unsigned mw,unsigned mh){
        if(!w||!h||!mw||!mh)return;
        if(mw>4096)mw=4096;if(mh>4096)mh=4096;
        if(w*mh>h*mw){h=h*mw/w;w=mw;}else{w=w*mh/h;h=mh;}
        if(!w)w=1;if(!h)h=1;
        while(w>4u*1024*1024/h){w=(w+1)/2;h=(h+1)/2;}
    }
    unsigned areaWidth()const{return win.width>12?win.width-12:0;}
    unsigned areaHeight()const{return win.height>92?win.height-92:0;}
    void clearVector(){
        if(vectorData)photoRelease(vectorData);
        vectorData=nullptr;vectorBytes=nativeW=nativeH=attemptW=attemptH=0;
    }
    void renderLog()const{
        char text[48]="PHOTO SVG RENDER ";char* p=text+17;
        number(p,image.width);*p++='x';number(p,image.height);*p++='\r';*p++='\n';*p=0;log(text);
    }
    static format::Status decode(const format::Source& source,Image& next,format::Info* info=nullptr,
                                 unsigned mw=0,unsigned mh=0,uint8_t** keep=nullptr){
        using Result=format::Status;
        if(source.bytes>format::MaxFile)return Result::Limit;
        format::Api api{};
        const auto opened=formatOpenStatus(api);
        if(opened!=Result::Ok)return opened;
        format::Session session{};
        auto rc=api.open(&source,&session);
        if(rc!=Result::Ok)return rc;
        if(info)*info=session.info;
        uint8_t* retained=nullptr;
        if(keep && (session.info.capabilities&format::DecodeAtSize)){
            // Keep the validated source, not merely a low-resolution bitmap.
            // Resizes re-render these bytes without another disk read.
            if(source.bytes>format::MaxFile)rc=Result::Limit;
            else{
                retained=static_cast<uint8_t*>(photoAllocate(uint32_t(source.bytes)));
                if(!retained)rc=Result::NoMemory;
                else rc=format::readRange(source,0,retained,uint32_t(source.bytes));
            }
            api.close(&session);
            if(rc==Result::Ok){const auto cached=format::memory(retained,uint32_t(source.bytes));rc=api.open(&cached,&session);}
        }
        if(rc==Result::Ok && mw&&mh&&(session.info.capabilities&format::DecodeAtSize)){
            next.width=session.info.width;next.height=session.info.height;fitted(next.width,next.height,mw,mh);
        }
        if(rc==Result::Ok)rc=api.decodeImage(&session,&heap,&next);
        api.close(&session);
        if(rc==Result::Ok && (!next.pixels || !next.width || !next.height ||
             next.stride<next.width || next.height>next.capacity/next.stride))rc=Result::Invalid;
        if(rc!=Result::Ok){discard(heap,next);if(retained)photoRelease(retained);}
        else if(keep)*keep=retained;
        return rc;
    }
    bool load(const Path& path){
        using Result=format::Status;
        FormatFile input;
        Image next{};format::Info info{};uint8_t* retained=nullptr;
        auto rc=input.open(path.text());
        if(rc==Result::Ok)rc=decode(input.source,next,&info,fit?areaWidth():0,fit?areaHeight():0,&retained);
        if(rc==Result::Ok)rc=input.check();
        if(rc!=Result::Ok){
            discard(heap,next);if(retained)photoRelease(retained);
            switch(rc){
            case Result::Limit:status="Image exceeds viewer limits";break;
            case Result::NoMemory:status="Not enough memory";break;
            case Result::Stale:status="File changed. Open again";break;
            case Result::Missing: case Result::Incompatible:status="Image library unavailable";break;
            case Result::Io:status="Cannot read image file";break;
            default:status="Unsupported or damaged image";break;
            }
            log("PHOTO DECODE REJECTED\r\n");return false;
        }
        discard(heap,image);clearVector();image=next;file=path;status=nullptr;panX=panY=0;
        if(retained){vectorData=retained;vectorBytes=uint32_t(input.source.bytes);nativeW=info.width;nativeH=info.height;renderLog();}
        log("PHOTO OPEN ");log(path.text());log("\r\n");return true;
    }
    bool adjacent(int direction){
        Path folder;
        if(file.drive()){if(file.child("..",folder)!=Error::ok)return false;}
        else if(Path::parse("D:\\Photos",folder)!=Error::ok)return false;
        // Walk the directory in filesystem order; wrap at either end.
        Path first,last,prev,next;bool found=false;uint32_t index=0;
        do{
            FileInfo rows[MaxEntries];ListResult result{};
            const ListRequest r{address(folder.text()),index,address(rows),MaxEntries,address(&result)};
            if(invoke(Call::FileList,address(&r))!=Ok || result.count>MaxEntries){status="Cannot read photo folder";return false;}
            for(unsigned i=0;i<result.count;++i){
                if((rows[i].flags&Directory) || !search::extensionMatches(rows[i].name,format::ImageExtensions))continue;
                Path candidate;if(folder.child(rows[i].name,candidate)!=Error::ok)continue;
                if(!first.drive())first=candidate;
                if(found && !next.drive())next=candidate;
                if(file.drive() && app::file_open::same(candidate.text(),file.text())){prev=last;found=true;}
                last=candidate;
            }
            if(result.next!=Invalid && result.next<=index){status="Invalid directory";return false;}
            index=result.next;
        }while(index!=Invalid);
        Path target=direction>0?(next.drive()?next:first):(prev.drive()?prev:last);
        if(!target.drive()){status="No photos in this folder";return false;}
        return load(target);
    }
    void refreshVector(){
        if(!vectorData||!nativeW||!nativeH)return;
        unsigned w=nativeW,h=nativeH;
        if(fit)fitted(w,h,areaWidth(),areaHeight());
        if((w==image.width&&h==image.height)||(w==attemptW&&h==attemptH))return;
        attemptW=w;attemptH=h;
        Image next{};auto source=format::memory(vectorData,vectorBytes);
        const auto rc=decode(source,next,nullptr,fit?areaWidth():0,fit?areaHeight():0);
        if(rc!=format::Status::Ok){status="Cannot render SVG at this size";return;}
        discard(heap,image);image=next;status=nullptr;renderLog();
    }
    bool draw(){
        refreshVector();
        if(!acquire())return false;
        auto& d=gdi.draw;const int w=int(win.width),h=int(win.height);
        d.fill(0,0,w,h,0x192a3c);d.fill(0,0,w,60,0xe5edf3);
        const char* labels[]={"Open","Previous","Next",fit?"100%":"Fit"};
        for(unsigned i=0;i<4;++i)gui.ui.button(button(i),labels[i],1);
        d.label(8,36,w-16,0x243d51,file.drive()?file.text():image.pixels?"Clipboard image":"D:\\Photos");
        const int areaW=w-12,areaH=h-92;
        if(image.pixels && areaW>0 && areaH>0){
            unsigned sw=vectorData?nativeW:image.width,sh=vectorData?nativeH:image.height;
            if(fit){
                if(sw*unsigned(areaH)>sh*unsigned(areaW)){sh=sh*unsigned(areaW)/sw;sw=unsigned(areaW);}
                else {sw=sw*unsigned(areaH)/sh;sh=unsigned(areaH);}
                if(!sw)sw=1;if(!sh)sh=1;
            }
            const int left=6+(areaW-int(sw))/2+(fit?0:panX),top=65+(areaH-int(sh))/2+(fit?0:panY);
            int x0=left>6?left:6,y0=top>65?top:65;
            int x1=left+int(sw)<w-6?left+int(sw):w-6,y1=top+int(sh)<65+areaH?top+int(sh):65+areaH;
            auto* dest=reinterpret_cast<uint32_t*>(surface.address);
            // Resize in the client, not in the OS compositor.
            for(int y=y0;y<y1;++y){
                const unsigned sy=unsigned(y-top)*image.height/sh;
                uint32_t* row=dest+unsigned(y)*surface.stride;
                for(int x=x0;x<x1;++x)row[x]=image.pixels[sy*image.stride+unsigned(x-left)*image.width/sw];
            }
        }else if(!image.pixels)d.caption(10,90,w-20,0xc6d8e5,"Open a photo");
        d.fill(0,h-24,w,24,0xe5edf3);
        char dims[80]{};char* end=dims;
        if(image.pixels){number(end,vectorData?nativeW:image.width);*end++=' ';*end++='x';*end++=' ';number(end,vectorData?nativeH:image.height);*end++=' ';*end++=' ';copyText(end,fit?"Fit":"100%",sizeof dims-unsigned(end-dims));}
        d.label(8,h-20,w-16,0x243d51,status?status:dims);
        gui.contextMenu->draw(&context);
        return surfaceSubmit(win.handle,surface,{0,0,w,h})==Ok;
    }
    void openInput(){
        Path folder;if(file.drive())file.child("..",folder);
        const FileDialogRequest request{FileOpen,folder.drive()?folder.text():"D:\\Photos",nullptr,
                                         "Images",format::ImageExtensions};
        FileDialogResult result{};log("PHOTO FILE DIALOG\r\n");
        int rc=showFileDialog(gui,gdi,win,surface,request,result);
        if(rc==FileDialogPower){closing=true;return;}
        if(rc==FileDialogError){status="Cannot create file dialog";return;}
        if(rc==FileDialogAccept){Path next;if(Path::parse(result.path,next)==Error::ok)load(next);}
    }
    void key(int k){
        if(k==K_COPY)copyImage();else if(k==K_PASTE)pasteImage();
        else if(k==K_F3 || k=='o')openInput();
        else if(k==' ' || k==K_RIGHT && fit)adjacent(1);
        else if(k==K_LEFT && fit)adjacent(-1);
        else if(k=='f' || k==K_F2){fit=!fit;panX=panY=0;}
        else if(!fit){if(k==K_RIGHT)panX-=32;if(k==K_LEFT)panX+=32;if(k==K_UP)panY+=32;if(k==K_DOWN)panY-=32;
            const int mx=int(image.width),my=int(image.height);if(panX>mx)panX=mx;if(panX< -mx)panX=-mx;if(panY>my)panY=my;if(panY< -my)panY=-my;}
    }
    enum : uint32_t { PreviousPhoto=menu::Custom,NextPhoto,FitPhoto,ActualSize,CopyImage,PasteImage };
    static bool imageFormat(uint32_t f){return f==clipboard::Bmp||f==clipboard::Png||f==clipboard::Jpeg;}
    bool clipboardReady(){return clipboard::validApi(clipboardApi)||openClipboard(clipboardApi)==Ok;}
    void copyImage(){
        if(!image.pixels||!clipboardReady()){status="No image or clipboard unavailable";return;}
        // Encode original raster pixels (or the current SVG raster), never the desktop.
        const uint32_t row=(image.width*3+3)&~3u;
        if(!row||image.height>(clipboard::MaxBytes-54)/row){status="Image exceeds clipboard capacity (1 MiB)";return;}
        const uint32_t bytes=54+row*image.height;auto* data=static_cast<uint8_t*>(photoAllocate(bytes));if(!data){status="Not enough memory";return;}
        memset(data,0,bytes);auto put=[&](unsigned pos,uint32_t v){for(unsigned j=0;j<4;++j)data[pos+j]=uint8_t(v>>(8*j));};
        data[0]='B';data[1]='M';put(2,bytes);put(10,54);put(14,40);put(18,image.width);put(22,image.height);data[26]=1;data[28]=24;put(34,row*image.height);
        for(unsigned y=0;y<image.height;++y){auto* dest=data+54+(image.height-1-y)*row;const auto* src=image.pixels+y*image.stride;for(unsigned x=0;x<image.width;++x){const uint32_t v=src[x];*dest++=uint8_t(v);*dest++=uint8_t(v>>8);*dest++=uint8_t(v>>16);}}
        const auto rc=clipboardApi.setData(clipboard::Bmp,data,bytes,nullptr,nullptr);photoRelease(data);
        status=rc==Ok?"Image copied":"Cannot copy image";if(rc==Ok)log("PHOTO IMAGE COPY PASS\r\n");
    }
    void pasteImage(const clipboard::Snapshot* expected=nullptr){
        clipboard::Snapshot snap{};if(!clipboardReady()){status="Clipboard unavailable";return;}
        if(expected)snap=*expected;else if(clipboardApi.query(&snap)!=Ok){status="Cannot read clipboard";return;}
        if(!imageFormat(snap.info.format)||!snap.info.bytes){status="Clipboard does not contain an image";return;}
        auto* data=static_cast<uint8_t*>(photoAllocate(snap.info.bytes));if(!data){status="Not enough memory";return;}
        const auto rc=clipboardApi.readData(&snap,data,snap.info.bytes,nullptr);Image next{};const bool ok=rc==Ok && decode(format::memory(data,snap.info.bytes),next)==format::Status::Ok;photoRelease(data);
        if(!ok){status=rc==clipboard::Stale?"Clipboard changed":"Cannot decode clipboard image";return;}
        discard(heap,image);clearVector();image=next;file={};panX=panY=0;status="Image pasted";log("PHOTO IMAGE PASTE PASS\r\n");
    }
    bool openMenu(int x,int y){
        // Cut remains disabled. Keep the path commands, and expose separate
        // typed image actions so files and text are never treated as pixels.
        if(!clipboard::validApi(clipboardApi))openClipboard(clipboardApi);
        commands.refresh(clipboardApi,clipboard::Utf8,file.drive()!=0,false,true);
        if(commands.snapshot.info.bytes>=MaxPath)commands.paste.flags|=menu::Disabled;
        commands.copy.label="Copy path";commands.copy.shortcut=nullptr;
        commands.cut.shortcut=nullptr;commands.paste.label="Open pasted path";commands.paste.shortcut=nullptr;
        menu::Item items[menu::MaxItems]={
            menu::standard(menu::Open),menu::separator(),commands.copy,commands.cut,commands.paste,
            menu::separator(),{PreviousPhoto,menu::Root,0,menu::NoIcon,"Previous",nullptr},
            {NextPhoto,menu::Root,0,menu::NoIcon,"Next",nullptr}};
        unsigned n=8;const menu::Item extension[]={menu::submenu(menu::Root,"Image clipboard"),{CopyImage,0,image.pixels?0u:uint32_t(menu::Disabled),menu::CopyIcon,"Copy image","Ctrl+C"},{PasteImage,0,imageFormat(commands.snapshot.info.format)?0u:uint32_t(menu::Disabled),menu::PasteIcon,"Paste image","Ctrl+V"}};
        menu::appendSection(items,menu::MaxItems,n,extension,3);history.append(clipboardApi,items,menu::MaxItems,n,clipboard::None,3);const unsigned view=n;items[n++]=menu::submenu(menu::Root,"View");items[n++]={FitPhoto,view,fit?uint32_t(menu::Checked):0u,menu::NoIcon,"Fit to window",nullptr};items[n++]={ActualSize,view,!fit?uint32_t(menu::Checked):0u,menu::NoIcon,"Actual size",nullptr};
        if(!gui.contextMenu->open(&context,{0,0,int(win.width),int(win.height)},x,y,items,n))return false;
        log("CONTEXT MENU OPEN\r\n");return true;
    }
    void menuCommand(uint32_t command){
        if(command==menu::Open)openInput();
        else if(command==PreviousPhoto)adjacent(-1);
        else if(command==NextPhoto)adjacent(1);
        else if(command==CopyImage)copyImage();
        else if(command==PasteImage)pasteImage(&commands.snapshot);
        else if(history.handles(command)){const auto rc=history.execute(clipboardApi,command);status=rc!=Ok?"Clipboard history changed":command==menu::ClipboardHistoryMenu::ClearCommand?"Clipboard history cleared":"Clipboard restored - use Ctrl+V";}
        else if(command==FitPhoto || command==ActualSize){
            fit=command==FitPhoto;panX=panY=0;log("CONTEXT MENU CUSTOM PASS\r\n");
        }else if(command==menu::Copy && file.drive()){
            if(menu::copyText(clipboardApi,file.text(),uint32_t(strlen(file.text())))==Ok){
                status="Path copied";log("CONTEXT MENU COPY PASS\r\n");
            }else status="Cannot copy path";
        }else if(command==menu::Paste){
            char text[MaxPath]{};Path next;
            const auto rc=menu::pasteText(clipboardApi,commands.snapshot,text,sizeof text);
            if(rc==Ok && Path::parse(text,next)==Error::ok && load(next)){
                log("CONTEXT MENU PASTE PASS\r\n");
            }else status=rc==clipboard::Stale?"Clipboard changed; open menu again":"Clipboard does not contain a readable photo path";
        }
    }
};
}
extern "C" void app_main(unsigned){
    using namespace os::user;
    Viewer viewer{};uint8_t atlas[SurfaceFontBytes];
    if(!openGdi(nullptr,viewer.gdi) || !openGui(viewer.gdi.draw,nullptr,viewer.gui) ||
       invoke(Call::SurfaceFont,address(atlas))!=Ok || !viewer.gdi.fontRows(atlas,sizeof atlas) ||
       windowCreate("Photo Viewer",480,350,viewer.win)!=Ok){log("PHOTO WINDOW ERROR\r\n");os::user::exit(1);}
    char argument[AppMaxArguments]{};const uint32_t n=appArguments(argument,sizeof argument);
    os::Path path;
    if(n && n<=sizeof argument && !argument[n-1] && argument[0]){
        if(os::Path::parse(argument,path)==os::Error::ok)viewer.load(path);
    }else viewer.adjacent(1);
    if(!viewer.draw())os::user::exit(2);
    os::drag::acceptFiles();
    log("PHOTO VIEWER READY\r\n");
    for(;;){
        WindowEvent e{};if(windowEvent(viewer.win.handle,e)!=Ok)break;
        if(e.kind==WinDrop){
            os::drag::Drop d;const auto rc=d.receive();os::Path next;
            if(rc!=Ok || d.info.items!=1 || os::Path::parse(d.paths(),next)!=os::Error::ok)viewer.status="Drop one photo";
            else if(viewer.load(next))log("PHOTO DROP OPEN\r\n");
            viewer.context={};if(!viewer.draw())break;continue;
        }
        const auto menuEvent=viewer.gui.contextMenu->step(&viewer.context,&e);
        bool redraw=(menuEvent.flags&menu::Redraw)!=0;
        if(menuEvent.flags&menu::Dismissed)log("CONTEXT MENU DISMISS\r\n");
        if(menuEvent.flags&menu::Chosen)viewer.menuCommand(menuEvent.command);
        if(menuEvent.flags&menu::Consumed){
            if(viewer.closing || (redraw && !viewer.draw()))break;
            continue;
        }
        if(e.kind==WinClose)break;
        if((e.kind==WinResize || e.kind==WinInputReset)){if(windowInfo(viewer.win.handle,viewer.win)!=Ok)break;redraw=true;log("PHOTO RESIZED\r\n");}
        else if(e.kind==WinPointer && (e.pressed&2))redraw=viewer.openMenu(e.x,e.y);
        else if(e.kind==WinKey && e.key==K_F7)redraw=viewer.openMenu(int(viewer.win.width)/2,int(viewer.win.height)/2);
        else if(e.kind==WinKey){viewer.key(int(e.key));redraw=true;}
        else if(e.kind==WinPointer && (e.pressed&1)){
            if(viewer.button(0).contains(e.x,e.y))viewer.openInput();
            else if(viewer.button(1).contains(e.x,e.y))viewer.adjacent(-1);
            else if(viewer.button(2).contains(e.x,e.y))viewer.adjacent(1);
            else if(viewer.button(3).contains(e.x,e.y)){viewer.fit=!viewer.fit;viewer.panX=viewer.panY=0;}
            else continue;
            redraw=true;
        }
        if(viewer.closing || (redraw && !viewer.draw()))break;
    }
    viewer.gdi.surface(nullptr);discard(heap,viewer.image);viewer.clearVector();windowClose(viewer.win.handle);
    log("PHOTO VIEWER CLOSED\r\n");os::user::exit();
}
