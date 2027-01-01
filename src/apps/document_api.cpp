#include "document_api.hpp"
#include "apps/ui_theme.hpp"
#include "user_libraries.hpp"
#include "system_memory.hpp"
#include "file_dialog_api.hpp"
#include <string.h>

namespace os::app {
namespace {
using namespace user;
Session session{};
SystemMemoryAdapter systemMemory{};
void* unifiedAllocate(uint32_t bytes){return systemMemory.allocate(bytes);}
int unifiedRelease(void* p){return systemMemory.release(p);}
void unifiedStats(MemoryStats* out){systemMemory.stats(out);}
Services api{};
OsConio conio{};
OsTui tui{};
UserGdi gdi{};
UserGui gui{};
SurfaceView surfaceView{};
bool surfaceActive,atlasReady;
// Allocate the optional atlas only in graphical clients. This also keeps
// the document image within its 96 KiB slot as toolbar artwork grows.
uint8_t* glyphAtlas;
bool loadAtlas(){
    // The enhanced atlas is already backed by the read-only UIFX mapping.
    if(theme::decor)return true;
    if(!glyphAtlas)glyphAtlas=static_cast<uint8_t*>(unifiedAllocate(SurfaceFontBytes));
    return glyphAtlas && invoke(Call::SurfaceFont,address(glyphAtlas))==Ok &&
           gdi.fontRows(glyphAtlas,SurfaceFontBytes);
}
void finish(uint32_t result){
    if(glyphAtlas)unifiedRelease(glyphAtlas);
    user::exit(result);
}
void readTheme(){
    const auto state=invoke(Call::ThemeState);
    if(state>ThemeMask)return;
    session.prefs.theme=state&ThemeAurora;
    session.prefs.startupTheme=(state&ThemeStartup)!=0;
    theme::select(session.prefs.theme);
}
char notice[128];
bool systemClient=false,systemGraphics=false,systemNavigation=false;
Error status(uint32_t r) {return fileError(r);}
template<class T> uint32_t call(Call op,const T& r) {return invoke(op,address(&r));}
void strcopy(char* p,const char* s,unsigned cap) {unsigned i=0;while(i+1<cap && s[i]){p[i]=s[i];++i;}p[i]=0;}
void logText(const char* text) {
    char b[MaxLog];while(*text){unsigned n=0;while(n+1<sizeof b && *text)b[n++]=*text++;b[n]=0;log(b);}
}
bool loadState() {
    DocumentState r{};
    if(call(Call::DocState,r)!=Ok)return false;
    session.browser={};
    if(r.directory[0])Path::parse(r.directory,session.browser.directory);
    if(r.selected[0])Path::parse(r.selected,session.browser.selected);
    if(r.clipboard[0])Path::parse(r.clipboard,session.browser.clipboard);
    session.browser.cursor=r.cursor;session.caller=Action(r.caller);
    session.mode={r.width,r.height,r.format};session.prefs={r.accent,r.pointerSpeed,r.videoMode};readTheme();
    session.viewOnly=r.viewOnly==1;session.openAssociated=r.viewOnly==2;
    session.desktop=r.desktop;
    strcopy(notice,r.notice,sizeof notice);session.notice=*notice?notice:nullptr;
    api.mouse=r.mouse!=0;
    return true;
}
bool storeState() {
    DocumentState r{};
    strcopy(r.directory,session.browser.directory.text(),MaxPath);
    strcopy(r.selected,session.browser.selected.text(),MaxPath);
    strcopy(r.clipboard,session.browser.clipboard.text(),MaxPath);
    r.cursor=session.browser.cursor;r.viewOnly=session.viewOnly;
    return call(Call::DocUpdate,r)==Ok;
}
bool storeSystem() {
    const auto result=call(Call::SystemUpdate,SystemPreferences{session.homeCursor,uint32_t(session.launchModule),
        session.prefs.accent,session.prefs.pointerSpeed,session.prefs.videoMode,session.prefs.startupGraphics});
    session.prefsSaveFailed=result==Unavailable;
    return result==Ok || result==Unavailable;
}
uint32_t mountedMask(){return invoke(Call::FileMask);}
Error space(char drive,Space& out) {
    DiskInfo d{};auto rc=call(Call::FileSpace,SpaceRequest{uint32_t(drive),address(&d)});
    if(rc==Ok) {
        const char* t=!strcmp(d.type,"FAT12")?"FAT12":!strcmp(d.type,"FAT16")?"FAT16":!strcmp(d.type,"FAT32")?"FAT32":!strcmp(d.type,"exFAT")?"exFAT":"Unknown";
        out={t,d.capacity,d.free};
    }return status(rc);
}
void entry(Entry& e,const FileInfo& f) {
    strcopy(e.name,f.name,NameCapacity);e.size=f.size;
    e.directory=(f.flags&Directory)!=0;e.readOnly=(f.flags&ReadOnly)!=0;e.hidden=(f.flags&Hidden)!=0;
    e.system=(f.flags&System)!=0;e.archive=(f.flags&Archive)!=0;
}
Error stat(const Path& p,Entry& e) {
    FileInfo f{};auto rc=call(Call::FileStat,StatRequest{address(p.text()),address(&f)});
    if(rc==Ok)entry(e,f);return status(rc);
}
Error list(const Path& p,Visitor visit,void* context) {
    // Directory pages must not consume a large part of the shared user stack.
    // Under memory pressure fall back to a single entry without extra heap.
    FileInfo local{};
    struct Page {FileInfo* rows;~Page(){if(rows)unifiedRelease(rows);}} page{static_cast<FileInfo*>(unifiedAllocate(sizeof(FileInfo)*MaxEntries))};
    FileInfo* rows=page.rows?page.rows:&local;
    const uint32_t capacity=page.rows?MaxEntries:1;
    ListResult result{};uint32_t first=0;
    do {
        auto rc=call(Call::FileList,ListRequest{address(p.text()),first,address(rows),capacity,address(&result)});
        if(rc!=Ok)return status(rc);
        for(unsigned i=0;i<result.count;++i){Entry e{};entry(e,rows[i]);if(!visit(context,e))return Error::ok;}
        first=result.next;
    }while(first!=Invalid);
    return Error::ok;
}
Error mkdir(const Path& p){return status(invoke(Call::FileMkdir,address(p.text())));}
Error removeFile(const Path& p){return status(invoke(Call::FileRemove,address(p.text())));}
Error read(const Path& p,void* dest,size_t bytes,size_t& done,FileSize offset) {
    uint32_t n=0;auto rc=call(Call::FileRead,ReadRequest{address(p.text()),address(dest),uint32_t(bytes),address(&n),uint32_t(offset),uint32_t(offset>>32)});
    done=n;return status(rc);
}
Error write(Call op,const Path& p,const void* data,size_t bytes,Error* primary) {
    uint32_t e=0;auto rc=call(op,WriteRequest{address(p.text()),address(data),uint32_t(bytes),address(&e)});
    if(primary)*primary=status(e);return status(rc);
}
Error save(const Path& p,const void* data,size_t bytes,Error* primary){return write(Call::FileSave,p,data,bytes,primary);}
Error create(const Path& p,const void* data,size_t bytes){return write(Call::FileCreate,p,data,bytes,nullptr);}
Error copyFile(const Path& src,const Path& dst,Replace replace,Error* primary) {
    uint32_t e=0;auto rc=call(Call::FileCopy,CopyRequest{address(src.text()),address(dst.text()),uint32_t(replace==Replace::yes),address(&e)});
    if(primary)*primary=status(e);return status(rc);
}
const OsMemory memory{unifiedAllocate,unifiedRelease,unifiedStats};
void field(int x,int y,int width,unsigned attr,const char* text) {
    char b[81];if(width<1 || width>80)return;
    strcopy(b,text,unsigned(width)+1);call(systemClient?Call::ConsoleField:Call::DocField,FieldRequest{x,y,width,attr,address(b)});
}
uint8_t glyph(uint8_t a,uint8_t b){return uint8_t(invoke(systemClient?Call::SystemGlyph:Call::DocGlyph,(uint32_t(a)<<8)|b));}
int event(Pointer* p){
    if(systemNavigation && !storeSystem())finish(uint32_t(Action::Rejected));
    const int key=int(invoke(systemClient && !systemGraphics?Call::InputEvent:Call::DocInput,address(p)));
    // A section may be open standalone and hosted at once. Read the current
    // broker values before acting on input, so a second instance never edits
    // a stale pointer speed, mode, accent or startup value.
    if(systemClient && !systemNavigation && (key!=K_POINTER || (p && p->pressed))){
        SystemSnapshot r{};
        if(call(Call::SystemState,r)==Ok){session.prefs={r.prefs.accent,r.prefs.pointerSpeed,r.prefs.videoMode,r.prefs.startupGraphics};readTheme();session.prefsSaveFailed=r.prefsSaveFailed!=0;}
    }
    return key;
}
uint32_t guiGeometry(GuiClientOp op,DocumentGeometry* out) {
    Call code;
    switch(op) {
    case GuiOpen:code=Call::DocOpen;break;
    case GuiInput:code=Call::DocGeometry;break;
    case GuiBegin:code=Call::DocBegin;break;
    case GuiPresent:code=Call::DocPresent;break;
    case GuiOverlay:code=Call::DocOverlay;break;
    default:return BadArgument;
    }
    if(op==GuiOpen){gdi.surface(nullptr);surfaceView={};surfaceActive=false;}
    if(op==GuiPresent && surfaceActive) {
        GdiRect damage{};
        const bool changed=gdi.damage(&damage)!=0;
        gdi.surface(nullptr);surfaceActive=false;
        if(changed && surfaceSubmit(0,surfaceView,damage)!=Ok) {
            logText("DOCUMENT SURFACE COMMIT ERROR\r\n");finish(uint32_t(Action::Rejected));
        }
    }
    const auto rc=invoke(code,address(out));
    if(rc==Ok && (op==GuiBegin || op==GuiOverlay)) {
        readTheme();
        gdi.surface(nullptr);surfaceActive=false;
        SurfaceView next{};
        if(out->cached && out->managed && surfaceAcquire(0,next)==Ok) {
            surfaceView=next;
            if(!atlasReady)atlasReady=loadAtlas();
            const GdiSurface target{reinterpret_cast<uint32_t*>(next.address),next.width,next.height,next.stride,next.bytes/4};
            surfaceActive=atlasReady && gdi.surfaceAt(&target,out->x+1,out->y+28);
            if(surfaceActive && op==GuiBegin) {
                gdi.draw.fill(out->x+1,out->y+28,next.width,next.height,theme::aurora()?unsigned(theme::WindowBody):0xf4f7fa);
                // Match the backend's initial client background, including the
                // resize grip drawn inside (rather than outside) the client.
                if(!theme::aurora() && !out->maximized)for(int i=3;i<=11;i+=4)
                    gdi.draw.line(out->x+out->w-i-2,out->y+out->h-3,
                                  out->x+out->w-3,out->y+out->h-i-2,0x596f85);
            }
        }
        if(!surfaceActive && surfaceView.token){surfaceRelease(0,surfaceView.token);surfaceView={};}
    }
    return rc;
}
int guiClip(GdiRect r){return gdi.clip(r);}
unsigned guiCount(){return invoke(Call::DocCount);}
void guiClose(){gdi.surface(nullptr);surfaceView={};surfaceActive=false;invoke(Call::DocClose);}
void docFill(int x,int y,int w,int h,unsigned rgb){call(Call::DocDraw,DocumentDraw{DocFill,x,y,w,h,rgb,0});}
void docText(int x,int y,unsigned rgb,const char* s){call(Call::DocDraw,DocumentDraw{DocText,x,y,16384,0,rgb,address(s)});}
Action launch(Action child) {
    if(!storeState())return Action::Rejected;
    auto rc=invoke(Call::DocLaunch,uint32_t(child));loadState();
    return rc<=uint32_t(Action::Launch)?Action(rc):Action::Rejected;
}
bool startWindow(){return startDocumentWindowResult()==Ok;}
bool startSketch(module::Id id){return id==module::Id::Window && invoke(Call::DocStartSketch)==Ok;}
const TaskApi tasks{current,nullptr,launch,startSketch,startWindow,nullptr};
Display systemDisplay{};
VideoMode modes[SystemModeCount];
void screenLabel(int x,int y,unsigned rgb,const char* s){gdi.draw.label(x,y,16384,rgb,s);}
void screenFill(int x,int y,int w,int h,unsigned rgb){call(Call::VideoFill,FillRequest{x,y,w,h,rgb});}
void screenText(int x,int y,unsigned rgb,const char* s){call(Call::VideoText,TextRequest{x,y,rgb,address(s)});}
int panel(const Services*,Bar& bar){
    if(surfaceActive) {
        GdiRect damage{};
        if(gdi.damage(&damage) && surfaceSubmit(SurfaceDesktop,surfaceView,damage)!=Ok)finish(uint32_t(Action::Rejected));
    }
    return int(call(Call::SystemPanel,SystemPanelRequest{bar.selected,bar.clickX,bar.clickY}));
}
void tone(unsigned hz){invoke(Call::Tone,hz);}
int link(){return invoke(Call::Link)==1;}
void irq(InterruptStats* p){invoke(Call::IrqStats,address(p));}
unsigned taskRead(TaskInfo* out,unsigned cap,TaskTotals* totals){
    if(!cap || cap>MaxTasks)return 0;
    TaskRecord rows[MaxTasks];uint32_t n=0;TaskSummary summary{};
    if(call(Call::TaskList,TaskListRequest{address(rows),cap,address(&n),totals?address(&summary):0})!=Ok || n>cap)return 0;
    if(totals)*totals={summary.ticks,summary.busyTicks,summary.totalKiB,summary.freeKiB};
    for(unsigned i=0;i<n;++i){const auto& r=rows[i];out[i]={r.id,r.parent,module::Id(r.program),
        r.stackBytes,r.dispatches,r.preemptions,r.addressSpace,TaskState(r.state),r.background!=0,uint8_t(r.privilege),false,r.cpuTicks,r.ramKiB,r.flags};}
    return n;
}
bool taskStart(module::Id id){return invoke(Call::TaskStart,uint32_t(id))==Ok;}
unsigned taskList(TaskInfo* out,unsigned cap){return taskRead(out,cap,nullptr);}
unsigned taskSnapshot(TaskInfo* out,unsigned cap,TaskTotals& totals){return taskRead(out,cap,&totals);}
uint32_t terminate(uint32_t pid){return invoke(Call::TaskTerminate,pid);}
bool monitor(bool on){return invoke(Call::TaskMonitor,on)==Ok;}
const TaskApi systemTasks{current,taskList,nullptr,taskStart,nullptr,nullptr,taskSnapshot,terminate,monitor};
void openDocumentGui() {
        const GdiHost graphics{OS_USER_GDI_ABI,sizeof(GdiHost),docFill,docText};
        if(!openGdi(&graphics,gdi)){logText("GDI USER ERROR\r\n");finish(uint32_t(Action::Rejected));}
        api.gdi=&gdi.draw;logText("GDI USER READY\r\n");
        const GuiClientHost widgets{OS_USER_GUI_ABI,sizeof(GuiClientHost),guiGeometry,guiClip,event,guiCount,guiClose};
        if(!openGui(gdi.draw,&widgets,gui)){logText("GUI USER ERROR\r\n");finish(uint32_t(Action::Rejected));}
        api.gui=&gui.ui;logText("GUI USER READY\r\n");
}

}
const menu::Api* contextMenuApi(){return gui.contextMenu;}
uint32_t* documentPixels(const GuiWindow& w,GdiRect r,uint32_t& stride) {
    if(!surfaceActive || !surfaceView.token || r.w<=0 || r.h<=0)return nullptr;
    const int x=r.x-w.frame.x-1,y=r.y-w.frame.y-28;
    if(x<0 || y<0 || unsigned(x)>=surfaceView.width || unsigned(y)>=surfaceView.height ||
       unsigned(r.w)>surfaceView.width-unsigned(x) || unsigned(r.h)>surfaceView.height-unsigned(y))return nullptr;
    // surfaceAt has already checked the binding's pitch and capacity.
    stride=surfaceView.stride;
    return reinterpret_cast<uint32_t*>(surfaceView.address)+unsigned(y)*stride+unsigned(x);
}
int chooseFileDialog(GuiWindow& w,const user::FileDialogRequest& q,user::FileDialogResult& r) {
    uint32_t rc;const int normal=user::showFileDialog(q,r,&rc);
    if(normal!=FileDialogError || !dialogFallbackAllowed(rc) || !gui.fileDialog)return normal;
    struct Context {GuiWindow& win;bool first;} ctx{w,true};
    const auto host=fileDialogHost(&ctx,
        [](void* p,GdiRect* rect)->int{
            auto& c=*static_cast<Context*>(p);
            DocumentGeometry d{};
            if(guiGeometry(GuiBegin,&d)!=Ok)return 0;
            c.win.frame={d.x,d.y,d.w,d.h};c.win.cached=d.cached;
            *rect={d.x+1,d.y+28,d.w-2,d.h-29};return guiClip(*rect);
        },
        [](void* p)->int{
            auto& c=*static_cast<Context*>(p);DocumentGeometry d{};
            if(guiGeometry(GuiPresent,&d)!=Ok)return 0;
            if(c.first){logText("FILE DIALOG FALLBACK READY\r\n");c.first=false;}return 1;
        },
        [](void* p,Pointer* pt)->int{
            auto& c=*static_cast<Context*>(p);
            for(;;){
                const int key=event(pt);
                if(key<0)return FileDialogWindowError;
                const int op=gui.ui.input(&c.win,key,pt);
                if(op==GUI_CLOSE)return FileDialogWindowClosed;
                if(op==GUI_HANDLED)continue;
                if(op!=GUI_PASS)return K_WINDOW_REFRESH;
                return key;
            }
        });
    const int fallback=gui.fileDialog(&host,&q,&r);
    return fallback==FileDialogClosed?FileDialogCancel:fallback;
}
uint32_t startDocumentWindowResult(){return storeState()?invoke(Call::DocStartWindow):Denied;}
Error documentVersion(const Path& p,FileVersion& v) {
    return status(call(Call::FileVersion,StatRequest{address(p.text()),address(&v)}));
}
Error documentReadVersion(const Path& p,void* b,size_t n,size_t& got,FileVersion& v) {
    uint32_t count=0;auto rc=call(Call::FileReadVersion,ReadVersionRequest{address(p.text()),address(b),uint32_t(n),address(&count),address(&v)});
    got=count;return status(rc);
}
Error documentSaveVersion(const Path& p,const void* b,size_t n,const FileVersion* expected,FileVersion& v,Error* primary) {
    uint32_t cause=0;auto rc=call(Call::FileSaveVersion,SaveVersionRequest{address(p.text()),address(b),uint32_t(n),address(expected),address(&v),address(&cause)});
    if(primary)*primary=status(cause);return status(rc);
}
Error documentSameFile(const Path& a,const Path& b,bool& same) {
    uint32_t value=0;auto rc=call(Call::FileSame,SameFileRequest{address(a.text()),address(b.text()),address(&value)});
    same=value!=0;return status(rc);
}
bool bindDocument(const Path& p,bool readOnly) {
    if(call(Call::DocBind,BindDocumentRequest{address(p.text()),uint32_t(readOnly)})!=Ok)return false;
    session.browser.selected=p;session.viewOnly=readOnly;return true;
}
uint32_t executeFile(module::Id id) {
    if(!storeState())return Denied;
    const auto rc=invoke(Call::DocExecute,uint32_t(id));
    if(!loadState())return Unavailable;
    return rc;
}
uint32_t executePath(const Path& exe,const Path& document) {
    if(!storeState())return Denied;
    return call(Call::DocExecutePath,AppPathRequest{address(exe.text()),document.drive()?address(document.text()):0});
}
void runDocument(ProgramMain main) {
    const ConioHost host{OS_CONIO_ABI,sizeof(ConioHost),field,glyph,event};
    if(invoke(Call::Version)!=Abi || !openConio(host,conio) || !openTui(conio,tui)) {
        logText("DOCUMENT LIBRARY ERROR\r\n");finish(uint32_t(Action::Rejected));
    }
    api={};api.abi=OS_MODULE_ABI;api.bytes=sizeof api;api.event=event;api.log=logText;
    api.fs={mountedMask,space,list,mkdir,read,stat,copyFile,save,message,create,removeFile};
    api.conio=&conio;api.tui=&tui;api.memory=&memory;api.tasks=&tasks;
    DocumentState wire{};
    if(call(Call::DocState,wire)!=Ok || !loadState())finish(uint32_t(Action::Rejected));
    if(wire.graphics) {
        openDocumentGui();
    } else {api.gui=nullptr;}
    if(invoke(Call::VideoFill,0)!=Denied || invoke(Call::InputEvent,0)!=Denied ||
       invoke(Call::DocState,0)!=BadAddress || invoke(Call::DocDraw,0)!=Denied || invoke(Call::DocOverlay,0)!=Denied)finish(uint32_t(Action::Rejected));
    logText("DOCUMENT USER API READY\r\n");
    const auto result=main(&api,session);
    storeState(); // Files commits navigation; Editor binds each successfully opened/saved document.
    finish(uint32_t(result));
}
bool commitSystemPreferences(){return storeSystem();}
void runSystem(ProgramMain main,module::Id program) {
    using module::Id;
    systemClient=true;
    const bool shell=program==Id::Desktop,home=program==Id::Home;
    systemNavigation=shell || home;
    SystemSnapshot r{};
    const auto caps=invoke(Call::Capabilities);
    if(invoke(Call::Version)!=Abi || !(caps&SystemUI) || call(Call::SystemState,r)!=Ok ||
       r.count>SystemModeCount || invoke(Call::SystemState,0)!=BadAddress ||
       invoke(Call::DocState,0)!=Denied || invoke(Call::FileRemove,0)!=(shell?BadAddress:Denied) ||
       invoke(shell?Call::ConsoleField:Call::VideoFill,0)!=Denied ||
       (!shell && invoke(Call::SystemPanel,0)!=Denied))finish(uint32_t(Action::Rejected));
    session.prefs={r.prefs.accent,r.prefs.pointerSpeed,r.prefs.videoMode,r.prefs.startupGraphics};readTheme();
    session.prefsSaveFailed=r.prefsSaveFailed!=0;
    session.homeCursor=r.prefs.homeCursor;session.launchModule=Id(r.prefs.launchModule);session.caller=Action(r.caller);
    session.mode={r.mode.width,r.mode.height,r.mode.format};
    strcopy(notice,r.notice,sizeof notice);session.notice=*notice?notice:nullptr;
    // Verify that changing an unrelated session field is rejected, without
    // changing the actual session or acquiring any device resource.
    auto forbidden=r.prefs;
    if(home || shell)forbidden.accent=(forbidden.accent+1)%3;
    else ++forbidden.homeCursor;
    if(call(Call::SystemUpdate,forbidden)!=Denied)finish(uint32_t(Action::Rejected));
    api={};api.abi=OS_MODULE_ABI;api.bytes=sizeof api;api.event=event;api.log=logText;api.mouse=r.mouse!=0;
    for(unsigned i=0;i<r.count;++i)modes[i]={r.modes[i].width,r.modes[i].height,r.modes[i].format};
    systemDisplay.modes=modes;systemDisplay.count=r.count;api.display=&systemDisplay;
    if(shell) {
        const GdiHost graphics{OS_USER_GDI_ABI,sizeof(GdiHost),screenFill,screenText};
        if(!openGdi(&graphics,gdi) || !gdi.clip({0,0,int(r.mode.width),int(r.mode.height)})) {
            logText("GDI USER ERROR\r\n");finish(uint32_t(Action::Rejected));
        }
        SurfaceView view{};
        if(surfaceAcquire(SurfacePanel,view)!=Denied)finish(uint32_t(Action::Rejected));
        if(surfaceAcquire(SurfaceDesktop,view)==Ok) {
            atlasReady=loadAtlas();
            const GdiSurface target{reinterpret_cast<uint32_t*>(view.address),view.width,view.height,view.stride,view.bytes/4};
            surfaceActive=atlasReady && gdi.surface(&target);
            if(surfaceActive) {
                // A surface-capable shell cannot bypass its owned desktop.
                const FillRequest blocked{0,0,1,1,0};
                if(call(Call::VideoFill,blocked)!=Denied ||
                   surfaceSubmit(SurfaceDesktop,view,{0,0,1,1})!=BadArgument)finish(uint32_t(Action::Rejected));
                surfaceView=view;
            }
            else {surfaceRelease(SurfaceDesktop,view.token);gdi.surface(nullptr);gdi.clip({0,0,int(r.mode.width),int(r.mode.height)});}
        }
        systemDisplay.fill=gdi.draw.fill;systemDisplay.text=theme::decor?screenLabel:gdi.draw.text;api.gdi=&gdi.draw;api.panel=panel;
        // The desktop uses the same Ring 3 widget table without a document
        // geometry broker. Only the existing owned desktop surface is drawn.
        if(!openGui(gdi.draw,nullptr,gui)){gui={};logText("SHELL CONTEXT MENU UNAVAILABLE\r\n");}
        logText("GDI USER READY\r\n");
    } else {
        const ConioHost host{OS_CONIO_ABI,sizeof(ConioHost),field,glyph,event};
        if(!openConio(host,conio) || !openTui(conio,tui)) {
            logText("SYSTEM LIBRARY ERROR\r\n");finish(uint32_t(Action::Rejected));
        }
        api.conio=&conio;api.tui=&tui;api.tasks=(caps&Tasks)?&systemTasks:nullptr;
        if(home)api.fs.list=list,api.fs.read=read,api.fs.stat=stat,api.fs.describe=message;
        else {api.tone=(caps&Devices) && r.tone?tone:nullptr;api.link=(caps&Devices) && r.link?link:nullptr;api.memory=&memory;api.interruptStats=(caps&Devices)?irq:nullptr;
              if(r.graphics){systemGraphics=true;openDocumentGui();}}
    }
    if(shell)api.fs.list=list,api.fs.read=read,api.fs.stat=stat,api.fs.describe=message;
    logText("SYSTEM USER API READY\r\n");
    const auto result=main(&api,session);
    finish(uint32_t(!systemNavigation || storeSystem()?result:Action::Rejected));
}
}
