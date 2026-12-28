#include "apps/user_libraries.hpp"
#include "apps/file_dialog_api.hpp"
#include "apps/file_open.hpp"
#include "user/photo_decode.hpp"

namespace {
using namespace os;
using namespace os::user;
using namespace os::photo;
const Heap heap{allocate,release};
void copyText(char* out,const char* in,unsigned cap){unsigned i=0;while(i+1<cap && in[i]){out[i]=in[i];++i;}out[i]=0;}
void number(char*& p,unsigned v){char b[12];unsigned n=0;do{b[n++]=char('0'+v%10);v/=10;}while(v);while(n)*p++=b[--n];*p=0;}
struct Viewer {
    WindowInfo win{};
    SurfaceView surface{};
    UserGdi gdi{};
    UserGui gui{};
    Image image{};
    Path file;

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
    bool load(const Path& path){
        FileInfo f{};const StatRequest st{address(path.text()),address(&f)};
        if(invoke(Call::FileStat,address(&st))!=Ok || (f.flags&Directory)){status="File not found";return false;}
        if(f.size<2 || f.size>MaxFile){status="File exceeds limit or is empty";return false;}
        const unsigned bytes=unsigned(f.size);
        auto* data=static_cast<uint8_t*>(allocate(bytes));if(!data){status="Not enough memory";return false;}
        bool ok=true;unsigned pos=0;
        while(pos<bytes){
            const unsigned count=bytes-pos>MaxTransfer?MaxTransfer:bytes-pos;
            uint32_t got=0;const ReadRequest r{address(path.text()),address(data+pos),count,address(&got),pos,0};
            if(invoke(Call::FileRead,address(&r))!=Ok || got!=count){ok=false;break;}pos+=got;
        }
        Image next{};if(ok)ok=decode(data,bytes,heap,next);release(data);
        if(!ok){status="Unsupported or damaged image (BMP / PNG / JPEG)";log("PHOTO DECODE REJECTED\r\n");return false;}
        discard(heap,image);image=next;file=path;status=nullptr;panX=panY=0;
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
                if((rows[i].flags&Directory) || !app::file_open::image(rows[i].name))continue;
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
    bool draw(){
        if(!acquire())return false;
        auto& d=gdi.draw;const int w=int(win.width),h=int(win.height);
        d.fill(0,0,w,h,0x192a3c);d.fill(0,0,w,60,0xe5edf3);
        const char* labels[]={"Open","Previous","Next",fit?"100%":"Fit"};
        for(unsigned i=0;i<4;++i)gui.ui.button(button(i),labels[i],1);
        d.label(8,36,w-16,0x243d51,file.drive()?file.text():"D:\\Photos");
        const int areaW=w-12,areaH=h-92;
        if(image.pixels && areaW>0 && areaH>0){
            unsigned sw=image.width,sh=image.height;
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
                for(int x=x0;x<x1;++x)row[x]=image.pixels[sy*image.width+unsigned(x-left)*image.width/sw];
            }
        }else if(!image.pixels)d.caption(10,90,w-20,0xc6d8e5,"Open a BMP, PNG or JPEG photo");
        d.fill(0,h-24,w,24,0xe5edf3);
        char dims[80]{};char* end=dims;
        if(image.pixels){number(end,image.width);*end++=' ';*end++='x';*end++=' ';number(end,image.height);*end++=' ';*end++=' ';copyText(end,fit?"Fit":"100%",sizeof dims-unsigned(end-dims));}
        d.label(8,h-20,w-16,0x243d51,status?status:dims);
        return surfaceSubmit(win.handle,surface,{0,0,w,h})==Ok;
    }
    void openInput(){
        Path folder;if(file.drive())file.child("..",folder);
        const FileDialogRequest request{FileOpen,folder.drive()?folder.text():"D:\\Photos",nullptr,
                                         "Images (*.bmp;*.png;*.jpg)","bmp;png;jpg;jpeg"};
        FileDialogResult result{};log("PHOTO FILE DIALOG\r\n");
        int rc=showFileDialog(gui,gdi,win,surface,request,result);
        if(rc==FileDialogPower){closing=true;return;}
        if(rc==FileDialogError){status="Cannot create file dialog";return;}
        if(rc==FileDialogAccept){Path next;if(Path::parse(result.path,next)==Error::ok)load(next);}
    }
    void key(int k){
        if(k==K_F3 || k=='o')openInput();
        else if(k==' ' || k==K_RIGHT && fit)adjacent(1);
        else if(k==K_LEFT && fit)adjacent(-1);
        else if(k=='f' || k==K_F2){fit=!fit;panX=panY=0;}
        else if(!fit){if(k==K_RIGHT)panX-=32;if(k==K_LEFT)panX+=32;if(k==K_UP)panY+=32;if(k==K_DOWN)panY-=32;
            const int mx=int(image.width),my=int(image.height);if(panX>mx)panX=mx;if(panX< -mx)panX=-mx;if(panY>my)panY=my;if(panY< -my)panY=-my;}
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
    log("PHOTO VIEWER READY\r\n");
    for(;;){
        WindowEvent e{};if(windowEvent(viewer.win.handle,e)!=Ok || e.kind==WinClose)break;
        bool redraw=false;
        if((e.kind==WinResize || e.kind==WinInputReset)){if(windowInfo(viewer.win.handle,viewer.win)!=Ok)break;redraw=true;log("PHOTO RESIZED\r\n");}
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
    viewer.gdi.surface(nullptr);discard(heap,viewer.image);windowClose(viewer.win.handle);
    log("PHOTO VIEWER CLOSED\r\n");os::user::exit();
}
