#include "apps/recycle_api.hpp"
#include "apps/fileops_api.hpp"
#include "core/api_error.hpp"


namespace {
using namespace os;
using namespace os::user;
struct Row {Path slot,origin;bool directory;};
struct Bin {
    UserGdi gdi{};UserGui gui{};WindowInfo win{};SurfaceView surface{};
    fileops::Client jobs;fileops::Handle pending{};
    Row* rows{};unsigned count{},selected{},offset{},next=Invalid;
    uint32_t mask{},revision{},lastPoll{};char drive='C';
    bool confirm{},dirty=true;const char* notice=nullptr;
    unsigned capacity()const{int n=(int(win.height)-102)/29;return n<1?1:n>int(MaxEntries)?MaxEntries:unsigned(n);}
    void load(){
        count=0;next=Invalid;selected=0;mask=invoke(Call::FileMask)&FileWatchDrives;
        Path base;recycle::root(drive,base);if(recycle::verifyStore(base)!=Ok){dirty=true;return;}
        FileInfo files[MaxEntries];ListResult out{};
        const ListRequest r{address(base.text()),offset,address(files),capacity(),address(&out)};
        if(invoke(Call::FileList,address(&r))==Ok){next=out.next;
            for(unsigned i=0;i<out.count;++i){Path slot,payload,origin;FileInfo f{};
                if(!recycle::slotName(files[i].name) || base.child(files[i].name,slot)!=Error::ok ||
                   recycle::entry(slot,payload,origin)!=Ok || fileops::tree::stat(payload,f)!=Ok)continue;
                rows[count++]={slot,origin,(f.flags&Directory)!=0};
            }}
        dirty=true;
    }
    void changeDrive(){
        for(unsigned i=1;i<=26;++i){char d=char('A'+(drive-'A'+i)%26);if(mask&(1u<<(d-'A'))){drive=d;offset=0;load();break;}}
    }
    void submit(bool purge){
        if(!count || pending.id)return;
        const auto rc=jobs.mutate(purge?fileops::PurgeItem:fileops::RestoreItem,rows[selected].slot.text(),"",pending);
        notice=rc==Ok?"Operation queued":rc<=uint32_t(Error::outOfMemory)?message(Error(rc)):apiError(rc);
        if(rc==Ok)log(purge?"RECYCLE PURGE QUEUED\r\n":"RECYCLE RESTORE QUEUED\r\n");
        confirm=false;dirty=true;
    }
    void poll(){
        if(uint32_t(ticks()-lastPoll)<25)return;lastPoll=ticks();
        if(pending.id){fileops::Status s{};auto rc=jobs.control(pending,fileops::Query,s);
            if(rc!=Ok || fileops::terminal(s.state)){notice=rc!=Ok?apiError(rc):s.state==fileops::Complete?"Operation complete":s.result<=uint32_t(Error::outOfMemory)?message(Error(s.result)):apiError(s.result);
                if(rc==Ok && s.state==fileops::Complete)log("RECYCLE COMPLETE\r\n");
                pending={};offset=0;load();}}
        FileWatchResult w{};if(!confirm && fileWatch(revision,FileWatchDrives,w,0)==Ok){if(w.changed){offset=0;load();}revision=w.revision;}
    }
    GdiRect button(unsigned i)const{int w=int(win.width)-16;return {8+int(i)*w/5,int(win.height)-29,w/5-3,23};}
    bool paint(){
        if(windowInfo(win.handle,win)!=Ok || surfaceAcquire(win.handle,surface)!=Ok)return false;
        GdiSurface target{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};
        if(!gdi.surface(&target))return false;auto& g=gdi.draw;const int w=win.width,h=win.height;
        g.fill(0,0,w,h,0xf3f7fa);g.fill(0,0,w,2,0x39b7a7);
        char title[]="Recycle bin - C:  (D: next drive)";title[14]=drive;
        g.caption(8,10,w-16,0x20364a,title);
        g.label(8,31,w-16,0x5b7589,"Original location");
        for(unsigned i=0;i<count && i<capacity();++i){int y=49+int(i)*29;g.fill(8,y,w-16,28,i==selected?0xc2e0ea:i%2?0xe7eef3:0xffffff);
            g.label(13,y+3,w-26,0x20364a,rows[i].origin.text());
            g.label(13,y+15,w-26,0x5b7589,rows[i].directory?"Folder":"File");}
        if(!count)g.label(12,59,w-24,0x5b7589,"No deleted items on this page.");
        if(notice)g.label(8,h-50,w-16,0x546a7d,notice);
        const char* labels[]={"Drive D","Prev","Next","Restore","Delete"};
        const bool enabled[]={true,offset!=0,next!=Invalid,count && !pending.id,count && !pending.id};
        for(unsigned i=0;i<5;++i)gui.ui.button(button(i),labels[i],enabled[i]);
        if(confirm){g.fill(0,0,w,h,0xe2ebf2);g.caption(12,14,w-24,0x20364a,"Permanently delete this item?");
            if(count)g.label(12,45,w-24,0x20364a,rows[selected].origin.text());
            g.label(12,72,w-24,0x974344,"The item cannot be restored after deletion.");
            gui.ui.button({12,h-45,w/2-18,28},"Delete (Enter)",true);
            gui.ui.button({w/2+6,h-45,w/2-18,28},"Cancel (Esc)",true);}
        dirty=false;return surfaceSubmit(win.handle,surface,{0,0,w,h})==Ok;
    }
    void command(unsigned i){
        if(i==0)changeDrive();
        if(i==1 && offset){offset=offset>capacity()?offset-capacity():0;load();}
        if(i==2 && next!=Invalid){offset=next;load();}
        if(i==3)submit(false);
        if(i==4 && count && !pending.id){confirm=true;dirty=true;}
    }
    bool event(const WindowEvent& e){
        if(e.kind==WinClose)return false;
        if(e.kind==WinResize || e.kind==WinFocus || e.kind==WinInputReset){windowInfo(win.handle,win);if(e.kind==WinResize && !confirm){offset=0;load();}dirty=true;return true;}
        if(confirm){if(e.kind==WinKey){if(e.key==K_ENTER)submit(true);if(e.key==K_ESC){confirm=false;dirty=true;}}
            if(e.kind==WinPointer && (e.pressed&1) && e.y>=int(win.height)-45){if(e.x<int(win.width)/2)submit(true);else {confirm=false;dirty=true;}}return true;}
        if(e.kind==WinKey){switch(e.key){
            case K_ESC:return false;case 'd':case 'D':command(0);break;case K_PAGEUP:command(1);break;case K_PAGEDOWN:command(2);break;
            case K_ENTER:case 'r':case 'R':command(3);break;case K_DELETE:case K_DELETE_PERMANENT:command(4);break;
            case K_UP:if(selected)--selected;dirty=true;break;case K_DOWN:if(selected+1<count)++selected;dirty=true;break;
            case K_F5:offset=0;load();break;}}
        if(e.kind==WinPointer && (e.pressed&1)){for(unsigned i=0;i<5;++i)if(button(i).contains(e.x,e.y)){command(i);return true;}
            if(e.y>=49 && unsigned((e.y-49)/29)<count){selected=unsigned((e.y-49)/29);dirty=true;}}
        return true;
    }
};
}
extern "C" void app_main(unsigned){
    using namespace os::user;
    if(ipcOpen(os::recycle::Endpoint)!=Ok)exit(1);
    Bin b;b.rows=static_cast<Row*>(allocate(sizeof(Row)*MaxEntries));if(!b.rows)exit(2);
    uint8_t atlas[SurfaceFontBytes];
    if(!openGdi(nullptr,b.gdi)||!openGui(b.gdi.draw,nullptr,b.gui)||invoke(Call::SurfaceFont,address(atlas))!=Ok||
       !b.gdi.fontRows(atlas,sizeof atlas)||b.jobs.open()!=Ok)exit(2);
    auto rc=windowCreate("Recycle bin",620,420,b.win);if(rc!=Ok)rc=windowCreate("Recycle bin",420,300,b.win);
    if(rc!=Ok)exit(3);
    b.load();if(!b.paint())exit(4);log("RECYCLE UI READY\r\n");
    while(!stopRequested()){
        WindowEvent e{};rc=windowEvent(b.win.handle,e,25);if(rc==Ok){if(!b.event(e))break;}else if(rc!=Timeout)break;
        b.poll();if(b.dirty && !b.paint())break;
    }
    windowClose(b.win.handle);release(b.rows);log("RECYCLE UI CLOSED\r\n");exit();
}
