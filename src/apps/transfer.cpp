#include "apps/fileops_api.hpp"
#include "core/api_error.hpp"
#include <string.h>

namespace {
using namespace os;
using namespace os::user;
using namespace os::fileops;
constexpr uint32_t Background=0xf3f7fa,Ink=0x20364a,Muted=0x5b7589,Accent=0x39b7a7,Selected=0xc2e0ea;
char* number(char* p,uint64_t n){char rev[21];unsigned i=0;do{auto q=n/10;rev[i++]=char('0'+unsigned(n-q*10));n=q;}while(n);while(i)*p++=rev[--i];*p=0;return p;}
char* add(char* p,const char* s){while(*s)*p++=*s++;*p=0;return p;}
char* mib(char* p,uint64_t bytes){p=number(p,bytes>>20);*p++='.';const unsigned frac=unsigned((bytes&0xfffff)*100/1048576);*p++=char('0'+frac/10);*p++=char('0'+frac%10);*p=0;return p;}
unsigned percent(uint64_t done,uint64_t total){if(!total)return 0;if(done>=total)return 100;while(total>~uint64_t(0)/100){total>>=1;done>>=1;}return unsigned(done*100/total);}
const char* operation(const Status& s){return s.flags&UndoJob?"Undo: ":s.flags&RedoJob?"Redo: ":s.flags&TrashJob?"Recycle: ":s.flags&RestoreJob?"Restore: ":s.flags&RenameJob?"Rename: ":s.flags&(DeleteJob|PurgeJob)?"Delete: ":s.flags&Move?"Move: ":"Copy: ";}
const char* historyKind(uint32_t k){return k==HistoryCopy?"Copy":k==HistoryMove?"Move":k==HistoryRename?"Rename":"Recycle";}
const char* state(const Status& s){switch(s.state){case Queued:return s.flags&Planning?"Planning":"Queued";case Running:return s.flags&Planning?"Planning":s.flags&(DeleteJob|PurgeJob)?"Deleting":s.flags&TrashJob?"Recycling":s.flags&RestoreJob?"Restoring":s.flags&RenameJob?"Renaming":s.flags&Move?"Moving":"Copying";case Paused:return "Paused";case Conflict:return "Conflict";case Complete:return "Done";case Canceled:return "Canceled";case Skipped:return "Skipped";default:return "Failed";}}
const char* resultText(uint32_t rc){return rc<=uint32_t(Error::outOfMemory)?message(Error(rc)):apiError(rc);}
struct Manager {
    Client client;UserGdi gdi{};UserGui gui{};WindowInfo win{};SurfaceView surface{};
    QueueSnapshot page{};Paths paths{};
    uint32_t offset{},selected{},described{},lastPoll{},lastState{},lastBatch{};
    bool modal{},all{},dirty=true,initial=true,valid{},shownConflict{};
    bool historyMode{};uint32_t historyOffset{};HistorySnapshot journal{};Handle replay{};
    const char* notice=nullptr;
    bool compact()const{return win.height<300;}
    unsigned visible()const{int n=(int(win.height)-(compact()?138:200))/25;return n<1?1:n>int(QueueRows)?QueueRows:unsigned(n);}
    unsigned historyVisible()const{const int n=(int(win.height)-92)/25;return n<1?1:n>int(HistoryRows)?HistoryRows:unsigned(n);}
    GdiRect historyToggle()const{return {int(win.width)-111,5,103,21};}
    GdiRect historyButton(unsigned i)const{const int w=int(win.width)-16;return {8+int(i)*w/4,int(win.height)-29,w/4-3,23};}
    bool refreshHistory(){
        if(replay.id){Status s{};const auto rc=client.batch(replay,s);if(rc!=Ok || terminal(s.state)){
            notice=rc!=Ok?resultText(rc):s.state==Complete?"Operation complete":"Undo/Redo failed; check transfers";
            if(rc==Ok)client.batch(replay,s,true);replay={};dirty=true;}}
        HistorySnapshot next{};auto rc=client.historyPage(historyOffset,historyVisible(),next);
        if(rc!=Ok){notice=resultText(rc);dirty=true;return true;}
        const unsigned count=next.undoCount+next.redoCount;
        if(historyOffset && historyOffset>=count){historyOffset=count?((count-1)/historyVisible())*historyVisible():0;rc=client.historyPage(historyOffset,historyVisible(),next);if(rc!=Ok)return true;}
        if(memcmp(&journal,&next,sizeof next)){journal=next;dirty=true;}return true;
    }
    void replayHistory(bool redo){
        if(replay.id)return;Handle h{};const auto rc=client.history(redo,h);
        notice=rc==Ok?"Operation queued":rc==Empty?"Nothing to undo/redo":rc==uint32_t(Error::conflict)||rc==uint32_t(Error::exists)?"History blocked: files changed or destination occupied":resultText(rc);
        if(rc==Ok)replay=h;dirty=true;refresh(true);
    }
    void toggleHistory(){historyMode=!historyMode;historyOffset=0;notice=nullptr;dirty=true;refresh(true);if(historyMode)log("TRANSFER HISTORY READY\r\n");}
    int footer()const{return int(win.height)-(compact()?58:124);}
    GdiRect row(unsigned i)const{return {8,76+int(i)*25,int(win.width)-16,24};}
    GdiRect button(unsigned i)const{const int w=int(win.width);const int count=i<4?4:5,col=i<4?int(i):int(i-4),y=footer()+(compact()?2:66)+(i>=4?25:0);
        return {8+col*(w-16)/count,y,(w-16)*(col+1)/count-(w-16)*col/count-3,23};}
    GdiRect conflictButton(unsigned i)const{const int w=int(win.width);const int col=int(i%2);
        return {16+col*(w-32)/2,int(win.height)-66+int(i/2)*27,(w-32)/2-4,24};}
    QueueRow* current(){for(unsigned i=0;i<page.rows;++i)if(page.entries[i].status.id==selected)return &page.entries[i];return nullptr;}
    bool refresh(bool force=false){
        const auto now=ticks();if(!force && now-lastPoll<25)return true;lastPoll=now;
        if(historyMode)return refreshHistory();
        if(replay.id){Status s{};auto rc=client.batch(replay,s);if(rc!=Ok || terminal(s.state)){notice=rc!=Ok?resultText(rc):s.state==Complete?"Operation complete":"Undo/Redo failed";if(rc==Ok)client.batch(replay,s,true);replay={};dirty=true;}}
        QueueSnapshot next{};auto rc=client.snapshot(offset,visible(),next);
        if(rc!=Ok){notice=resultText(rc);if(valid)dirty=true;valid=false;return true;}
        if(offset>=next.count && offset){offset=next.count?((next.count-1)/visible())*visible():0;rc=client.snapshot(offset,visible(),next);if(rc!=Ok)return true;}
        // A new conflict opens a prompt, including when it is on another page.
        if(next.conflicts && (!shownConflict || initial)){
            offset=(next.firstConflict/visible())*visible();
            if(next.offset!=offset && client.snapshot(offset,visible(),next)!=Ok)return true;
            selected=next.entries[next.firstConflict-offset].status.id;modal=true;all=false;shownConflict=true;dirty=true;
        }else if(!next.conflicts)shownConflict=false;
        if(next.count!=page.count || next.rows!=page.rows || next.active!=page.active || next.done!=page.done ||
            next.total!=page.total || next.bytesPerSecond!=page.bytesPerSecond || next.conflicts!=page.conflicts ||
            next.planning!=page.planning || memcmp(next.entries,page.entries,sizeof next.entries))dirty=true;
        page=next;valid=true;initial=false;
        if(!current()){selected=page.rows?page.entries[0].status.id:0;described=0;dirty=true;}
        auto* r=current();
        if(r && (described!=selected || lastState!=r->status.state || lastBatch!=r->batch)){
            paths={};if(client.describe(client.handle(selected),paths)==Ok)described=selected;else described=0;
            lastState=r->status.state;lastBatch=r->batch;dirty=true;
        }else if(!r)paths={};
        if(modal && (!r || r->status.state!=Conflict)){modal=false;dirty=true;}
        return true;
    }
    void pick(unsigned i){if(i<page.rows){selected=page.entries[i].status.id;described=0;refresh(true);dirty=true;}}
    void movePage(bool forward){const auto per=visible();if(forward && offset+page.rows<page.count)offset+=page.rows;
        else if(!forward && offset)offset=offset>per?offset-per:0;else return;
        selected=0;described=0;refresh(true);dirty=true;}
    void moveSelection(int delta){unsigned i=0;while(i<page.rows && page.entries[i].status.id!=selected)++i;
        if(delta<0){if(i)pick(i-1);else if(offset){movePage(false);if(page.rows)pick(page.rows-1);}}
        else if(i+1<page.rows)pick(i+1);else if(offset+page.rows<page.count)movePage(true);}
    void control(unsigned cmd){
        auto* r=current();if(!r)return;Status s{};auto rc=client.control(client.handle(selected),cmd,s);
        notice=rc==Ok?nullptr:resultText(rc);if(rc==Ok){if(cmd==Pause)log("TRANSFER PAUSE\r\n");if(cmd==Resume)log("TRANSFER RESUME\r\n");if(cmd==Cancel)log("TRANSFER CANCEL\r\n");if(cmd==RunNext)log("TRANSFER RUN NEXT\r\n");}
        refresh(true);dirty=true;
    }
    void bulk(unsigned cmd){auto rc=client.queueControl(cmd);notice=rc==Ok?nullptr:resultText(rc);refresh(true);dirty=true;}
    void decide(unsigned choice){
        auto* r=current();if(!r || r->status.state!=Conflict)return;
        if(choice==fileops::Replace && (r->status.flags&(NoReplace|DirectoryJob)))return;
        const auto h=client.handle(selected);Status s{};const auto rc=all && r->batch?client.resolveAll(h,choice):client.control(h,choice,s);
        notice=rc==Ok?nullptr:resultText(rc);
        if(rc==Ok){log(choice==fileops::Replace?"TRANSFER REPLACE\r\n":choice==Skip?"TRANSFER SKIP\r\n":"TRANSFER KEEP BOTH\r\n");if(all&&r->batch)log("TRANSFER APPLY ALL\r\n");modal=false;all=false;shownConflict=false;}
        refresh(true);dirty=true;
    }
    void text(int x,int y,int w,const char* s,uint32_t color=Ink){if(w>0)gdi.draw.label(x,y,w,color,s);}
    void bar(int x,int y,int w,int h,unsigned p){if(w<1)return;gdi.draw.fill(x,y,w,h,0xdbe5ec);if(p)gdi.draw.fill(x,y,w*int(p)/100,h,Accent);}
    void rateText(char* buf,uint64_t rate,uint64_t done,uint64_t total,bool planning){
        char* p=mib(buf,rate);p=add(p," MiB/s  |  ETA ");
        if(planning || !rate || done>=total)p=add(p,"--");else{const auto remaining=(total-done)/rate;const uint32_t sec=remaining>0xffffffffu?0xffffffffu:uint32_t(remaining); if(sec>=3600){p=number(p,sec/3600);p=add(p,"h ");}p=number(p,(sec/60)%60);p=add(p,"m ");p=number(p,sec%60);p=add(p,"s");}
    }
    void paintHistory(){
        const int w=int(win.width),h=int(win.height);auto& g=gdi.draw;char line[160];
        text(8,8,w-126,"Operation history");gui.ui.button(historyToggle(),"Transfers (H)",true);
        char* p=add(line,"Undo: ");p=number(p,journal.undoCount);p=add(p,"  Redo: ");number(p,journal.redoCount);text(8,31,w-16,line);
        for(unsigned i=0;i<journal.rows && i<historyVisible();++i){const auto& a=journal.entries[i];const int y=53+25*int(i);g.fill(8,y,w-16,24,i%2?0xe7eef3:0xffffff);
            p=add(line,a.redo?"Redo  ":"Undo  ");p=add(p,historyKind(a.kind));p=add(p,": ");p=add(p,a.name);if(a.items>1){p=add(p,"  (+");p=number(p,a.items-1);add(p,")");}text(12,y+5,w-24,line);}
        if(!journal.rows)text(8,57,w-16,"No reversible operations recorded",Muted);
        text(8,h-49,w-16,notice?notice:journal.flags&HistoryBlocked?"History invalidated by filesystem changes or irreversible operations":journal.flags&HistoryBusy?"Undo/Redo in progress":"Session history; newest action first",Muted);
        const bool busy=(journal.flags&HistoryBusy)||replay.id;
        gui.ui.button(historyButton(0),"Undo Ctrl+Z",!busy&&journal.undoCount);gui.ui.button(historyButton(1),"Redo Ctrl+Y",!busy&&journal.redoCount);
        gui.ui.button(historyButton(2),"Prev",historyOffset!=0);gui.ui.button(historyButton(3),"Next",historyOffset+journal.rows<journal.undoCount+journal.redoCount);
    }
    bool paint(){
        if(windowInfo(win.handle,win)!=Ok)return false;
        if(surfaceAcquire(win.handle,surface)!=Ok)return false;
        const GdiSurface target{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};
        if(!gdi.surface(&target))return false;
        const int w=int(win.width),h=int(win.height);auto& g=gdi.draw;
        g.fill(0,0,w,h,Background);g.fill(0,0,w,2,Accent);
        if(historyMode){paintHistory();dirty=false;return surfaceSubmit(win.handle,surface,{0,0,w,h})==Ok;}
        char line[160];char* p=number(line,page.active);p=add(p," active   ");p=number(p,page.waiting);p=add(p," queued   ");p=number(p,page.paused);p=add(p," paused   ");p=number(p,page.conflicts);p=add(p," conflicts");
        text(8,8,w-126,valid?line:"FileOps unavailable",Ink);gui.ui.button(historyToggle(),"History (H)",true);
        p=add(line,"Total: ");p=mib(p,page.done);p=add(p," / ");p=mib(p,page.total);p=add(p," MiB");if(page.planning)p=add(p,"  (planning...)");else{p=add(p,"  ");p=number(p,percent(page.done,page.total));p=add(p,"%");}
        text(8,26,w-16,line);
        bar(8,44,w-16,8,percent(page.done,page.total));
        text(8,56,w-16,"Operation");text(w*48/100,56,w*23/100,"State");text(w*73/100,56,w*25/100,"Progress");
        for(unsigned i=0;i<page.rows && i<visible();++i){const auto& a=page.entries[i];const auto& s=a.status;auto r=row(i);
            g.paint(r,s.id==selected?Selected:i%2?0xe7eef3:0xffffff);
            p=add(line,operation(s));add(p,a.name);text(r.x+4,r.y+4,w*46/100-12,line);
            text(w*48/100,r.y+4,w*23/100,state(s),s.state==Conflict?0xa34524:Ink);
            const unsigned pc=s.state==Complete?100:percent(s.done,s.total);bar(w*73/100,r.y+8,w*17/100,8,pc);p=number(line,pc);add(p,"%");
            text(w*91/100,r.y+4,w*9/100-4,line);
        }
        if(!page.rows)text(12,80,w-24,"No file operations");
        auto* r=current();const int y=footer();
        g.fill(0,y-3,w,1,0xcddbe4);
        if(!compact()){
        if(r){
            char detail[MaxPath+12];p=add(detail,"From: ");add(p,paths.source);text(8,y,w-16,detail);
            p=add(detail,"To: ");add(p,paths.destination);text(8,y+16,w-16,detail);
            p=mib(line,r->status.done);p=add(p,"/");p=mib(p,r->status.total);p=add(p," MiB  |  ");rateText(p,r->bytesPerSecond,r->status.done,r->status.total,(r->status.flags&Planning)!=0);text(8,y+32,w-16,line,Muted);
        }else {rateText(line,page.bytesPerSecond,page.done,page.total,page.planning!=0);text(8,y+32,w-16,line,Muted);}
        if(notice)text(8,y+49,w-16,notice,0xa34524);
        else if(r && r->status.state==Failed)text(8,y+49,w-16,resultText(r->status.result),0xa34524);
        else if(r && r->status.state==Conflict)text(8,y+49,w-16,"Resolve conflict (Enter)",0xa34524);
        else{p=add(line,"Overall: ");rateText(p,page.bytesPerSecond,page.done,page.total,page.planning!=0);text(8,y+49,w-16,line,Muted);}
        }
        const bool paused=r&&r->status.state==Paused,live=r&&!terminal(r->status.state),canPause=r&&runnable(r->status.state);
        const char* labels[]={paused?"Resume":"Pause","Cancel","Run next","Resolve","Prev","Next","Pause all","Resume all","Clear"};
        const bool enabled[]={paused||canPause,live,canPause,r&&r->status.state==Conflict,offset>0,offset+page.rows<page.count,page.active>page.paused+page.conflicts,page.paused!=0,page.completed||page.incomplete};
        for(unsigned i=0;i<9;++i)gui.ui.button(button(i),labels[i],enabled[i]);
        if(modal && r){
            // In-window modal prompt: background controls are not routed until dismissed.
            g.fill(0,0,w,h,0xe2ebf2);g.fill(0,0,w,3,Accent);
            g.caption(14,12,w-28,Ink,"A file or folder with this name exists");
            if(compact()){text(14,33,w-28,paths.source);text(14,50,w-28,paths.destination);}
            else {text(14,36,w-28,"Choose what to do with this operation.");text(14,56,w-28,"Source:");text(14,72,w-28,paths.source);text(14,90,w-28,"Destination:");text(14,106,w-28,paths.destination);}
            if(r->batch){g.fill(14,h-99,15,15,0xffffff);if(all)g.fill(17,h-96,9,9,Accent);text(35,h-99,w-49,"Apply to all conflicts in this batch (A)");}
            if(notice)text(14,h-116,w-28,notice,0xa34524);
            gui.ui.button(conflictButton(0),"Replace (R)",!(r->status.flags&(NoReplace|DirectoryJob)));
            gui.ui.button(conflictButton(1),"Skip (S)",true);gui.ui.button(conflictButton(2),"Keep both (K)",true);gui.ui.button(conflictButton(3),"Later (Esc)",true);
        }
        dirty=false;return surfaceSubmit(win.handle,surface,{0,0,w,h})==Ok;
    }
    void click(unsigned i){auto* r=current();switch(i){
        case 0:if(r && (runnable(r->status.state)||r->status.state==Paused))control(r->status.state==Paused?Resume:Pause);break;
        case 1:if(r&&!terminal(r->status.state))control(Cancel);break;
        case 2:if(r&&runnable(r->status.state))control(RunNext);break;
        case 3:if(r&&r->status.state==Conflict){modal=true;all=false;dirty=true;}break;
        case 4:movePage(false);break;case 5:movePage(true);break;case 6:bulk(PauseAll);break;case 7:bulk(ResumeAll);break;case 8:bulk(ClearFinished);break;
    }}
    bool event(const WindowEvent& e){
        if(e.kind==WinClose)return false;
        if(e.kind==WinResize||e.kind==WinInputReset||e.kind==WinFocus){if(windowInfo(win.handle,win)!=Ok)return false;refresh(true);dirty=true;return true;}
        if(modal){
            if(e.kind==WinKey){switch(e.key){case 'r':case 'R':decide(fileops::Replace);break;case 's':case 'S':decide(Skip);break;case 'k':case 'K':decide(KeepBoth);break;case 'a':case 'A':if(current()&&current()->batch){all=!all;dirty=true;}break;case K_ESC:modal=false;dirty=true;break;}}
            if(e.kind==WinPointer&&(e.pressed&1)){for(unsigned i=0;i<4;++i)if(conflictButton(i).contains(e.x,e.y)){if(i==3){modal=false;dirty=true;}else decide(i==0?fileops::Replace:i==1?Skip:KeepBoth);return true;}
                if(e.y>=int(win.height)-105 && e.y<int(win.height)-82 && current()&&current()->batch){all=!all;dirty=true;}}
            return true;
        }
        if(e.kind==WinKey && (e.key=='h' || e.key=='H')){toggleHistory();return true;}
        if(e.kind==WinKey && (e.key==K_UNDO || e.key==K_REDO)){replayHistory(e.key==K_REDO);return true;}
        if(e.kind==WinPointer && (e.pressed&1) && historyToggle().contains(e.x,e.y)){toggleHistory();return true;}
        if(historyMode){
            if(e.kind==WinKey){if(e.key==K_ESC){toggleHistory();return true;}if(e.key==K_PAGEUP && historyOffset)historyOffset=historyOffset>historyVisible()?historyOffset-historyVisible():0;
                if(e.key==K_PAGEDOWN && historyOffset+journal.rows<journal.undoCount+journal.redoCount)historyOffset+=journal.rows;refresh(true);dirty=true;}
            if(e.kind==WinPointer && (e.pressed&1)){for(unsigned i=0;i<4;++i)if(historyButton(i).contains(e.x,e.y)){
                if(i<2)replayHistory(i==1);else {if(i==2 && historyOffset)historyOffset=historyOffset>historyVisible()?historyOffset-historyVisible():0;
                    if(i==3 && historyOffset+journal.rows<journal.undoCount+journal.redoCount)historyOffset+=journal.rows;refresh(true);dirty=true;}break;}}
            return true;
        }
        if(e.kind==WinKey){switch(e.key){
            case K_ESC:return false;case K_HOME:offset=0;selected=0;refresh(true);dirty=true;break;case K_END:offset=page.count?((page.count-1)/visible())*visible():0;selected=0;refresh(true);if(page.rows)pick(page.rows-1);break;case K_UP:moveSelection(-1);break;case K_DOWN:moveSelection(1);break;case K_PAGEUP:movePage(false);break;case K_PAGEDOWN:movePage(true);break;
            case 'p':case 'P':click(0);break;case K_DELETE:click(1);break;case 'n':case 'N':click(2);break;case K_ENTER:click(3);break;
            case 'a':case 'A':bulk(PauseAll);break;case 'u':case 'U':bulk(ResumeAll);break;case K_F5:refresh(true);dirty=true;break;case K_F4:bulk(ClearFinished);break;
        }}
        if(e.kind==WinPointer&&(e.pressed&1)){for(unsigned i=0;i<9;++i)if(button(i).contains(e.x,e.y)){click(i);return true;}
            for(unsigned i=0;i<page.rows && i<visible();++i)if(row(i).contains(e.x,e.y)){pick(i);return true;}}
        return true;
    }
};
}
extern "C" void app_main(unsigned){
    using namespace os::user;
    if(ipcOpen(os::fileops::TransferUiEndpoint)!=Ok)exit(1);
    Manager m;uint8_t atlas[SurfaceFontBytes];
    if(!openGdi(nullptr,m.gdi)||!openGui(m.gdi.draw,nullptr,m.gui)||invoke(Call::SurfaceFont,address(atlas))!=Ok||
       !m.gdi.fontRows(atlas,sizeof atlas)||m.client.open()!=Ok)exit(2);
    auto rc=windowCreate("File transfers",680,420,m.win);
    if(rc!=Ok)rc=windowCreate("File transfers",460,310,m.win);
    if(rc!=Ok)rc=windowCreate("File transfers",300,220,m.win);
    if(rc!=Ok)exit(3);
    m.refresh(true);if(!m.paint())exit(4);log("TRANSFER UI READY\r\n");
    while(!stopRequested()){
        WindowEvent e{};rc=windowEvent(m.win.handle,e,25);
        if(rc==Ok){if(!m.event(e))break;}
        else if(rc!=Timeout)break;
        m.refresh();if(m.dirty && !m.paint())break;
    }
    windowClose(m.win.handle);log("TRANSFER UI CLOSED\r\n");
    exit();
}

