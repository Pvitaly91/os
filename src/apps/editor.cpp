#include "core/program.hpp"
#include "apps/scroll_api.hpp"
#include "apps/ui_theme.hpp"
#include "text.hpp"
#include "apps/file_open.hpp"
#include "apps/association_api.hpp"
#include "core/api_error.hpp"
#include <string.h>
#ifdef OS_USER_DOCUMENT
#include "document_api.hpp"
#include "apps/format_library.hpp"
#include "apps/context_menu_api.hpp"
#include "apps/drag_drop_api.hpp"
#else
#include "core/session.hpp"
#endif

namespace {
using namespace os;
using namespace os::app;
// Only complete, versioned bytes can enter editable storage. The read-only
// pager below intentionally handles continuation at page boundaries itself.
const char* validateDocument(const TextBuffer& text) {
    if(text.length>text.capacity)return "Invalid document size";
#ifdef OS_USER_DOCUMENT
    format::Api codec{};
    if(!user::openFormat(codec))return "Format library unavailable";
    const auto source=format::memory(text.data,uint32_t(text.length));
    const auto result=codec.validateText(&source);
    if(result==format::Status::Missing || result==format::Status::Incompatible)return "UTF-8 library unavailable";
    if(result!=format::Status::Ok)return "Not a UTF-8 text file";
#endif
    return text.valid()?nullptr:"Not a UTF-8 text file";
}
struct Editor {
    const Services& api;
    Session& session;
    GuiWindow window{};
    bool graphical() const {return window.placement!=nullptr;}
    void bind(const Path& file,bool readOnly=false) {
#ifdef OS_USER_DOCUMENT
        if(!bindDocument(file,readOnly))report("EDITOR TITLE UPDATE FAILED ",file.text());
#else
        session.browser.selected=file;session.viewOnly=readOnly;
        if(graphical())gui_backend_title(&window,session.browser.selected.name());
        report("EDITOR TITLE ",file.name());
#endif
    }
    int dialog(TuiDialog& prompt,const char* log) {
        if (graphical()) api.gui->dialog(&window,&prompt);
        else api.tui->dialog(&prompt);
        api.log(log);
        return graphical()?api.gui->readDialog(&window,&prompt):api.tui->readDialog(&prompt,session.mode.width!=0);
    }
    void report(const char* action,const char* detail) const {
        api.log(action); api.log(detail); api.log("\r\n");
    }
    // Both launch paths use the same document and editing commands.
    int input(Pointer& p,bool dragging=false,bool popup=false) {
        if (!graphical()) return api.conio->event(nullptr);
        for (;;) {
            int key=api.event(&p);
            if(popup || key==K_DROP)return key;
            int op=api.gui->input(&window,key,&p);
            if(key==K_POINTER && !window.capture && (dragging || (p.pressed&2)))return key;
            if (op==GUI_HANDLED || (op==GUI_MOVED && window.cached)) continue;
            if (op==GUI_CLOSE) return K_ESC;
            if (op==GUI_PASS) return key;
            return 0; // new geometry, repaint the current document
        }
    }
    int choosePath(Path& out,const Path& current,bool saving=false,bool* replace=nullptr) {
        if(replace)*replace=false;
#ifdef OS_USER_DOCUMENT
        if(graphical()){
            Path directory;
            if(current.drive())current.child("..",directory);
            const user::FileDialogRequest request{saving?user::FileSave:user::FileOpen,
                directory.drive()?directory.text():"C:\\",
                saving && current.drive()?current.name():nullptr,nullptr,nullptr};
            user::FileDialogResult result{};
            api.log(saving?"EDITOR SAVE AS\r\n":"EDITOR OPEN\r\n");
            const int rc=chooseFileDialog(window,request,result);
            if(rc==user::FileDialogPower)return K_F10;
            if(rc==user::FileDialogAccept && Path::parse(result.path,out)==Error::ok && !out.root()){
                if(replace)*replace=result.replace!=0;return K_ENTER;
            }
            if(rc!=user::FileDialogError)return K_ESC;
            // Even a failed browser must not turn Save into a silent cancel.
            api.log("FILE DIALOG PATH FALLBACK\r\n");
        }
#endif
        char name[PathCapacity]="C:\\";
        TuiEdit edit{name,sizeof name,3,0};
        TuiDialog prompt{saving?"Save as":"Open file",saving?"Path for a UTF-8 file (any extension)":"Path to an existing UTF-8 file",graphical()?"File browser unavailable; enter full path":nullptr,
                         saving?"Save":"Open",&edit,TUI_ALLOW_POWER,1};
        for (;;) {
            int result=dialog(prompt,saving?"EDITOR SAVE AS\r\n":"EDITOR OPEN\r\n");
            if (result==TUI_POWER) return K_F10;
            if (result!=TUI_ACCEPT) return K_ESC;
            if (Path::parse(name,out)==Error::ok && !out.root()) {
                if(saving && replace){
                    Entry entry{};
                    if(api.fs.stat(out,entry)==Error::ok){
                        if(entry.directory || entry.readOnly || entry.hidden || entry.system || systemPath(out)){
                            prompt.message="Destination is protected or a folder.";continue;
                        }
                        TuiDialog confirm{"Save as","Replace existing file?",out.text(),"Replace",nullptr,0,0};
                        if(dialog(confirm,"EDITOR REPLACE?\r\n")!=TUI_ACCEPT)continue;
                        *replace=true;
                    }
                }
                return K_ENTER;
            }
            prompt.message="Invalid path. Enter a file name with its drive.";
        }
    }
    Action failure(const char* error) {
        report("EDIT REFUSED ",error);
        for (;;) {
            if (graphical()) {
                api.gui->begin(&window);
                auto r=window.frame;
                api.gdi->caption(r.x+16,r.y+50,r.w-32,0xa03540,error);
                api.gdi->text(r.x+16,r.y+76,0x253b50,"Esc to return");
                api.gui->present(&window);
            } else {
                for (int i=0;i<25;++i) api.conio->field(0,i,80,0x17,"");
                api.tui->frame(10,9,60,7,"Cannot open");
                api.tui->label(13,11,54,0x0e,error);
                api.tui->label(13,13,54,0x0f,"Esc to return");
            }
            Pointer p{}; int k=input(p);
            if (k==K_ESC) return returnFromApp(session);
            if (k==K_F10) return Action::Shutdown;
        }
    }
};
struct Layout {
    GdiRect page,first,second,third;
    int columns,rows;
    explicit Layout(const Editor& ed) {
        auto r=ed.window.frame;
        page={r.x+10,r.y+64,r.w-20,r.h-102};
        first={r.x+10,r.y+34,92,24}; second={r.x+108,r.y+34,92,24}; third={r.x+206,r.y+34,104,24};
        columns=ed.graphical()?(page.w-30)/GUI_FONT_W:78;
        rows=ed.graphical()?(page.h-12)/18:22;
    }
};
struct Position {
    int x,y;
    void advance(char c,int width) {
        if (c=='\r' || c=='\n') { x=0; ++y; return; }
        x+=c=='\t' ? 4-x%4 : 1;
        if (x>=width) { x=0; ++y; }
    }
};
void beginPage(Editor& ed,const Layout& l,const char* name,const char* status,bool readOnly,bool dirty) {
    const auto& a=ed.api;
    if (ed.graphical()) {
        a.gui->begin(&ed.window);
        const auto& g=*a.gdi;
        GdiRect r=ed.window.frame;
        if (readOnly) {
            a.gui->button(l.first,"Previous",1);
            a.gui->button(l.second,"Next",1);
        } else {
            a.gui->button(l.first,dirty?"Save * F2":"Save F2",1);
            a.gui->button(l.second,"Open F3",1);
            a.gui->button(l.third,"Save as F4",1);
        }
        int x=readOnly?l.second.x+102:l.third.x+l.third.w+6;
        g.label(x,r.y+41,r.x+r.w-x-10,0x253b50,name);
        g.paint(l.page,0xffffff);
        g.caption(r.x+12,r.y+r.h-25,r.w-28,0x38546b,status);
    } else {
        auto screen=a.conio->field;
        screen(0,0,80,0x30,readOnly?"  VIEW":dirty?"  EDIT *":"  EDIT");
        a.tui->label(10,0,68,0x30,name);
        for (int row=1;row<23;++row) screen(0,row,80,0x17,"");
        screen(0,23,80,0x0e,status);
        screen(0,24,80,0x30,readOnly?"  Up / Down Pages      Esc Close":
               " F2 Save  F3 Open  F4 Save as  Arrows Move  Esc Close");
    }
}
void character(const Editor& ed,const Layout& l,int x,int y,const char* s,size_t remaining,bool cursor,bool selected=false) {
    unsigned char c=remaining?(unsigned char)*s:' ';
    const auto encode=ed.graphical()?ed.api.gdi->glyph:ed.api.conio->glyph;
    uint8_t g=remaining>=2?encode(c,(uint8_t)s[1]):0;
    if(ed.graphical() && theme::decor && remaining>=3 && c==0xe2 && uint8_t(s[1])==0x80 && uint8_t(s[2])==0x99)g=0xfa;
    char glyph[]={g ? char(g) : c>=127 ? '.' : c<32 ? ' ' : char(c),0};
    if (ed.graphical()) {
        int px=l.page.x+8+x*GUI_FONT_W,py=l.page.y+6+y*18;
        if(selected){int cells=c==9?4-x%4:1;if(cells>l.columns-x)cells=l.columns-x;ed.api.gdi->fill(px,py-1,cells*GUI_FONT_W,18,0xb8dcea);}
        if (cursor) ed.api.gdi->fill(px-1,py-2,1,GUI_FONT_H+2,0x087ca3);
        if (*glyph!=' ') ed.api.gdi->text(px,py,0x253b50,glyph);
    } else ed.api.conio->field(1+x,1+y,1,cursor?0x70:selected?0x3f:0x1f,glyph);
}
// F3, protected documents and files beyond the edit limit use the editor's
// bounded, read-only stream. Never hand a partial document to save().
Action readOnly(Editor& ed,const Path& file,FileSize size,const char* reason) {
    FileSize history[128],offset=0;
    unsigned pages=0;bool bound=false;
    for (;;) {
        Layout l(ed);
        char buf[4096+3]; size_t got=0;
        Error rc=ed.api.fs.read(file,buf,sizeof buf,got,offset);
        if (rc!=Error::ok) return ed.failure(ed.api.fs.describe(rc));
        const TextBuffer sample{buf,got,0,false,sizeof buf};
        if(!sample.valid(offset+got<size))return ed.failure("Not a UTF-8 text file");
        if(!bound){ed.bind(file,true);bound=true;}
        beginPage(ed,l,file.text(),reason,true,false);
        Position pos{}; size_t consumed=0;
        while (consumed<got && consumed<4096 && pos.y<l.rows) {
            size_t index=consumed++;
            unsigned char c=buf[index];
            if (c=='\r' && consumed<got && buf[consumed]=='\n') ++consumed;
            if (c!='\r' && c!='\n' && c!='\t') {
                character(ed,l,pos.x,pos.y,buf+index,got-index,false);
                if (c>=0xc2 && c<=0xf4) {
                    unsigned tail=c<0xe0?1:c<0xf0?2:3;
                    while (tail-- && consumed<got && (buf[consumed]&0xc0)==0x80) ++consumed;
                }
            }
            pos.advance(char(c),l.columns);
        }
        if (ed.graphical()) ed.api.gui->present(&ed.window);
        ed.report("VIEW ",file.text());
        Pointer p{};
        int key=ed.input(p);
        if (key==K_POINTER && (p.pressed&1)) {
            if (l.first.contains(p.x,p.y)) key=K_UP;
            if (l.second.contains(p.x,p.y)) key=K_DOWN;
        }
        if (key==K_F10) return Action::Shutdown;
        if (key==K_ESC || key==K_ENTER || key==K_F3) return returnFromApp(ed.session);
        if ((key==K_DOWN || key==K_PAGEDOWN) && consumed && offset<size && size-offset>consumed) {
            if (pages==128) {
                for (unsigned i=1;i<128;++i) history[i-1]=history[i];
                --pages;
            }
            history[pages++]=offset;
            offset+=consumed;
        }
        if (key==K_UP || key==K_PAGEUP) offset=pages?history[--pages]:0;
    }
}
Position cursorPos(const TextBuffer& text,int width) {
    Position cursor{};
    for (size_t i=0;i<text.cursor;i=text.next(i)) cursor.advance(text.data[i],width);
    return cursor;
}
size_t locate(const TextBuffer& text,int width,int x,int y) {
    Position pos{};
    size_t i=0;
    while (i<text.length && (pos.y<y || (pos.y==y && pos.x<x))) {
        Position next=pos;
        next.advance(text.data[i],width);
        if (next.y>y) break;
        pos=next;
        i=text.next(i);
    }
    return i;
}
}

#ifdef OS_USER_DOCUMENT
#include "document_api.hpp"
#include "apps/format_library.hpp"
static os::app::Action documentMain(
#else
extern "C" os::app::Action app_main(
#endif
const os::app::Services* api,os::app::Session& session) {
    using namespace os;
    using namespace os::app;
    if (!accepts(api)) return Action::Rejected;
    Editor ed{*api,session};
    if (nativeWindow(*api,session,module::Id::Editor)) {
        const char* title=session.browser.selected.drive()?session.browser.selected.name():"Editor";
        if (!api->gui->open(&ed.window,&session.editorWindow,session.mode,session.prefs.accent,title,400,240))
            return Action::Rejected;
        api->log("EDITOR GUI READY\r\n");

    } else {
        if (!acceptsText(api)) return Action::Rejected;
        api->log("EDITOR TEXT READY\r\n");
    }
    Path file=session.browser.selected;
    const auto back=returnFromApp(session);
    Entry info{};
    Error rc=Error::ok;
    if(file.drive()) {
        rc=api->fs.stat(file,info);
        if (rc!=Error::ok || info.directory) return ed.failure(rc!=Error::ok?api->fs.describe(rc):"Select a file");
        if (session.caller==Action::Files && session.viewOnly)
            return readOnly(ed,file,info.size,"Read only   F3 / Esc Close");
        if (systemPath(file) || info.readOnly || info.system || info.hidden)
            return readOnly(ed,file,info.size,"Read only   Protected file");
    }
    const OsMemory* mem=api->memory;
    struct EditStorage {
        const OsMemory* memory;
        char* data=nullptr;
        size_t capacity=0;
        ~EditStorage() { if (data) memory->release(data); }
        bool reserve(size_t need,size_t used=0) {
            if(need<=capacity)return true;
            if(!memory || !memory->allocate || !memory->release)return false;
            size_t next=capacity?capacity:TextBuffer::InitialCapacity;
            while(next<need){if(next>SIZE_MAX/2){next=need;break;}next*=2;}
            auto* p=static_cast<char*>(memory->allocate(next));
            if(!p && next!=need){next=need;p=static_cast<char*>(memory->allocate(next));}
            if(!p)return false;
            if(data){memcpy(p,data,used);memory->release(data);}
            data=p;capacity=next;return true;
        }
        void swap(EditStorage& other){
            auto* p=data;data=other.data;other.data=p;
            const auto n=capacity;capacity=other.capacity;other.capacity=n;
        }
    } storage{mem};
    if(info.size>SIZE_MAX || !storage.reserve(info.size>TextBuffer::InitialCapacity?size_t(info.size):TextBuffer::InitialCapacity))
        return file.drive()?readOnly(ed,file,info.size,"Read only   Not enough memory to edit"):ed.failure("Out of memory");
    TextBuffer text{storage.data,0,0,false,storage.capacity};
    FileVersion version{};
    if(file.drive()) {
        rc=documentReadVersion(file,text.data,text.capacity,text.length,version);
        if (rc!=Error::ok) return ed.failure(api->fs.describe(rc));
        if (const auto* problem=validateDocument(text)) return ed.failure(problem);
        text.cursor=text.length;
        ed.bind(file);
    } else api->log("EDITOR NEW\r\n");
#ifdef OS_USER_DOCUMENT
    if(ed.graphical() && ed.window.managed)drag::acceptFiles();
#endif
    const char* status="UTF-8   US keyboard";
    bool first=true,uncertain=false,dragging=false;
#ifdef OS_USER_DOCUMENT
    clipboard::Api clip{};
    menu::State popup{};
    menu::ClipboardCommands commands{};
    menu::ClipboardHistoryMenu history{};
    const auto* widgets=contextMenuApi();
    auto ensureClipboard=[&](){return clipboard::validApi(clip)?user::Ok:user::openClipboard(clip);};
    auto showClipboardError=[&](uint32_t rc){
        status=rc==clipboard::Stale?"Clipboard changed; retry":rc==clipboard::BufferTooSmall?"Clipboard data too large":user::apiError(rc);
        ed.report("EDITOR CLIPBOARD ERROR ",status);
    };
    auto transfer=[&](int key,const clipboard::Snapshot* expected=nullptr){
        if(key==K_COPY || key==K_CUT){
            const auto n=text.selectionBytes();
            if(!n){status="Select text first";return;}
            if(n>clipboard::MaxBytes){status="Selection exceeds clipboard capacity (1 MiB)";return;}
            auto rc=ensureClipboard();
            if(rc==user::Ok)rc=menu::copyText(clip,text.data+text.start(),uint32_t(n));
            if(rc!=user::Ok){showClipboardError(rc);return;}
            // Only a successful clipboard publication may remove document bytes.
            if(key==K_CUT){text.replace(nullptr,0);status="Cut to clipboard - unsaved";api->log("EDITOR CUT\r\n");}
            else {status="Copied to clipboard";api->log("EDITOR COPY\r\n");}
            return;
        }
        auto rc=ensureClipboard();clipboard::Snapshot snap{};
        if(rc==user::Ok){if(expected)snap=*expected;else rc=clip.query(&snap);}
        if(rc!=user::Ok){showClipboardError(rc);return;}
        if(!clipboard::validInfo(snap.info) || snap.info.format!=clipboard::Utf8){status="Clipboard does not contain text";api->log("EDITOR PASTE BLOCKED\r\n");return;}
        EditStorage incoming{mem};const size_t n=snap.info.bytes;
        if(!incoming.reserve(n+1)){status="Not enough memory; edits kept";return;}
        rc=menu::pasteText(clip,snap,incoming.data,uint32_t(incoming.capacity));
        if(rc!=user::Ok){showClipboardError(rc);return;}
        const TextBuffer sample{incoming.data,n,0,false,incoming.capacity};
        if(!sample.valid()){status="Clipboard text contains unsupported characters";return;}
        const size_t kept=text.length-text.selectionBytes();
        if(n>SIZE_MAX-kept || !storage.reserve(kept+n,text.length)){status="Not enough memory; edits kept";return;}
        text.data=storage.data;text.capacity=storage.capacity;
        if(!text.replace(incoming.data,n)){status="Cannot insert clipboard text; edits kept";return;}
        status="Pasted from clipboard - unsaved";api->log("EDITOR PASTE\r\n");
    };
#endif
    ScrollBar scrollbar;bool manualScroll=false;unsigned scrollTop=0,total=0;int measuredColumns=0;bool measure=true;
    for (;;) {
        Layout l(ed);
        const Position cursor=cursorPos(text,l.columns);
        if(ed.graphical()&&(measure||measuredColumns!=l.columns)){auto end=text;end.cursor=text.length;total=unsigned(cursorPos(end,l.columns).y)+1;measuredColumns=l.columns;measure=false;}
        int top=manualScroll?int(ScrollBar::bound(scrollTop,total,unsigned(l.rows))):cursor.y>=l.rows ? cursor.y-l.rows+1 : 0;
        const GdiRect track{l.page.x+l.page.w-14,l.page.y,14,l.page.h};
        const char* name=file.drive()?file.text():"Untitled";
        beginPage(ed,l,name,status,false,text.dirty);
        Position pos{};
        for (size_t i=0;pos.y<top+l.rows;i=text.next(i)) {
            if (pos.y>=top) character(ed,l,pos.x,pos.y-top,text.data+i,text.length-i,i==text.cursor,text.selected() && i>=text.start() && i<text.end());
            if (i==text.length) break;
            pos.advance(text.data[i],l.columns);
        }
#ifdef OS_USER_DOCUMENT
        if(ed.graphical() && menu::valid(widgets) && popup.depth)widgets->draw(&popup);
#endif
        if (ed.graphical()) {scrollbar.draw(*api->gdi,track,total,unsigned(l.rows),unsigned(top));api->gui->present(&ed.window);}
        if (first) { ed.report("EDIT ",name); first=false; }
        Pointer p{};
#ifdef OS_USER_DOCUMENT
        int key=ed.input(p,dragging||scrollbar.dragging,popup.depth!=0);
        if(key==K_DROP){popup={};dragging=false;}
        if(key!=K_DROP && menu::valid(widgets)){
            const auto event=menu::documentEvent(key,&p);
            const auto result=widgets->step(&popup,&event);
            if(result.flags&menu::Chosen){measure=true;manualScroll=false;
                dragging=false;
                if(result.command==menu::SelectAll){text.selectAll();status="All text selected";api->log("EDITOR SELECT ALL\r\n");}
                else if(result.command==menu::Copy)transfer(K_COPY);
                else if(result.command==menu::Cut)transfer(K_CUT);
                else if(result.command==menu::Paste)transfer(K_PASTE,&commands.snapshot);
                else if(history.handles(result.command)){const auto rc=history.execute(clip,result.command);if(rc!=user::Ok)showClipboardError(rc);else {status=result.command==menu::ClipboardHistoryMenu::ClearCommand?"Clipboard history cleared":"Clipboard restored - use Ctrl+V";api->log(result.command==menu::ClipboardHistoryMenu::ClearCommand?"CLIP HISTORY CLEAR\r\n":"CLIP HISTORY RESTORE\r\n");}}
                continue;
            }
            if(result.flags&menu::Consumed)continue;
            if(ed.graphical() && key==K_POINTER && (p.pressed&2) && l.page.contains(p.x,p.y)){
                dragging=false;
                if(!text.selected())text.move(locate(text,l.columns,(p.x-l.page.x-5)/GUI_FONT_W,top+(p.y-l.page.y-6)/18));
                const auto rc=ensureClipboard();
                if(rc==user::Ok)commands.refresh(clip,clipboard::Utf8,text.selected(),text.selected(),true);
                else {commands={};commands.copy=menu::standard(menu::Copy,false);commands.cut=menu::standard(menu::Cut,false);commands.paste=menu::standard(menu::Paste,false);}
                menu::Item items[menu::MaxItems]={commands.copy,commands.cut,commands.paste};unsigned count=3;
                history.append(clip,items,menu::MaxItems,count,clipboard::Utf8,2);items[count++]=menu::separator();items[count++]=menu::standard(menu::SelectAll,text.length!=0);
                const auto f=ed.window.frame;
                if(widgets->open(&popup,{f.x+1,f.y+28,f.w-2,f.h-29},p.x,p.y,items,count))api->log("EDITOR CONTEXT MENU OPEN\r\n");
                continue;
            }
        }
        if(key==K_COPY || key==K_CUT || key==K_PASTE){dragging=false;measure=true;manualScroll=false;transfer(key);continue;}
#else
        int key=ed.input(p,dragging||scrollbar.dragging);
#endif
        if(ed.graphical()){
            unsigned offset=unsigned(top);
            if(scrollbar.input(key,p,track,total,unsigned(l.rows),offset)){
                manualScroll=true;scrollTop=offset;dragging=false;continue;
            }
        }
        if(key!=K_POINTER || (p.pressed&1) || dragging)manualScroll=false; if(key!=K_POINTER)measure=true;
        if(key!=K_POINTER)dragging=false;
        if(key==K_SELECT_ALL){text.selectAll();status="All text selected";api->log("EDITOR SELECT ALL\r\n");continue;}
        if(key==K_POINTER && dragging){
            if(!(p.buttons&1)){dragging=false;continue;}
            int x=(p.x-l.page.x-5)/GUI_FONT_W,y=(p.y-l.page.y-6)/18+top;
            if(x<0)x=0;if(x>l.columns)x=l.columns;if(y<0)y=0;
            text.move(locate(text,l.columns,x,y),true);continue;
        }
        if (key==K_POINTER && (p.pressed&1)) {
            if (l.first.contains(p.x,p.y)) key=K_F2;
            else if (l.second.contains(p.x,p.y)) key=K_F3;
            else if (l.third.contains(p.x,p.y)) key=K_F4;
            else if (l.page.contains(p.x,p.y)) {
                text.move(locate(text,l.columns,(p.x-l.page.x-5)/GUI_FONT_W,top+(p.y-l.page.y-6)/18));
                text.anchor=text.cursor;dragging=true;
                continue;
            }
        }
        if (key==K_ESC || key==K_F10) {
            if (text.dirty) {
                TuiDialog prompt{"Text editor","Discard unsaved changes?",name,
                                 "Discard",nullptr,0,0};
                if (ed.dialog(prompt,"EDIT DISCARD?\r\n")!=TUI_ACCEPT) {
                    api->log("EDIT RESUME\r\n"); continue;
                }
            }
            return key==K_F10 ? Action::Shutdown : back;
        }
        const bool extend=key>=K_SELECT_LEFT && key<=K_SELECT_END;
        if(extend){const int ordinary[]={K_LEFT,K_RIGHT,K_UP,K_DOWN,K_HOME,K_END};key=ordinary[key-K_SELECT_LEFT];}
        if (key==K_UP || key==K_DOWN || key==K_HOME || key==K_END) {
            int x=key==K_HOME?0:key==K_END?l.columns:cursor.x;
            int y=cursor.y+(key==K_DOWN?1:key==K_UP?-1:0);
            if (y>=0) text.move(locate(text,l.columns,x,y),extend);
        }
        else if (key==K_LEFT) text.move(!extend && text.selected()?text.start():text.previous(),extend);
        else if (key==K_RIGHT) text.move(!extend && text.selected()?text.end():text.next(text.cursor),extend);
        else if (key==K_BACK) {text.erase();if(text.dirty)status="Unsaved changes";}
        else if (key==K_DELETE) {text.eraseForward();if(text.dirty)status="Unsaved changes";}
        else if (key==K_F3 || key==K_DROP) {
            Path next;
#ifdef OS_USER_DOCUMENT
            if(key==K_DROP){
                drag::Drop d;auto r=d.receive();
                if(r!=user::Ok || d.info.items!=1 || Path::parse(d.paths(),next)!=Error::ok){status="Drop one UTF-8 text file";continue;}
                api->log("EDITOR DROP RECEIVED\r\n");
            }
#endif
            if(text.dirty) {
                TuiDialog prompt{"Text editor","Discard unsaved changes?",name,"Discard",nullptr,0,0};
                if(ed.dialog(prompt,"EDIT DISCARD?\r\n")!=TUI_ACCEPT)continue;
            }
            if(key!=K_DROP){
                int k=ed.choosePath(next,file);
                if(k==K_F10)return Action::Shutdown;
                if(k!=K_ENTER)continue;
            }
            Entry entry{};
            rc=api->fs.stat(next,entry);
            if(rc!=Error::ok || entry.directory){status=rc!=Error::ok?api->fs.describe(rc):"Select a file";continue;}
            if(systemPath(next) || entry.readOnly || entry.system || entry.hidden)
                return readOnly(ed,next,entry.size,"Read only   Protected file");
            EditStorage replacement{mem};
            if(entry.size>SIZE_MAX || !replacement.reserve(entry.size>TextBuffer::InitialCapacity?size_t(entry.size):TextBuffer::InitialCapacity)){
                status="Not enough memory; current edits kept";continue;
            }
            TextBuffer loaded{replacement.data,0,0,false,replacement.capacity};
            FileVersion loadedVersion{};
            rc=documentReadVersion(next,loaded.data,loaded.capacity,loaded.length,loadedVersion);
            if(rc!=Error::ok){status=api->fs.describe(rc);continue;}
            if(const auto* problem=validateDocument(loaded)){status=problem;continue;}
            loaded.cursor=loaded.length;
            storage.swap(replacement);
            text=loaded;
            file=next;version=loadedVersion;ed.bind(file);uncertain=false;first=true;status="UTF-8   US keyboard";
        }
        else if (key==K_F4 || (key==K_F2 && (text.dirty || !file.drive()) && !uncertain)) {
            Error primary=Error::ok;
            Path target=file;
            FileVersion replacementVersion{},savedVersion{};
            const FileVersion* expected=file.drive()?&version:nullptr;
            if(!file.drive() || key==K_F4) {
                bool replace=false;
                const int k=ed.choosePath(target,file,true,&replace);
                if(k==K_F10)return Action::Shutdown;
                if(k!=K_ENTER)continue;
                expected=nullptr;
                bool same=file.drive() && file_open::same(file.text(),target.text());
                if(file.drive() && replace && !same){
                    rc=documentSameFile(file,target,same);
                    if(rc!=Error::ok && rc!=Error::notFound){status=api->fs.describe(rc);continue;}
                }
                if(same)expected=&version;
                else if(replace){
                    // Confirm the specific version AFTER sampling it. The
                    // shared path dialog cannot promise the target stayed
                    // unchanged while its overwrite prompt was displayed.
                    rc=documentVersion(target,replacementVersion);
                    if(rc!=Error::ok){status=api->fs.describe(rc);continue;}
                    TuiDialog confirm{"Replace file","Replace the current version of this file?",target.text(),"Replace",nullptr,0,0};
                    if(ed.dialog(confirm,"EDITOR VERSION REPLACE?\r\n")!=TUI_ACCEPT)continue;
                    expected=&replacementVersion;
                }
            }
            rc=systemPath(target)?Error::denied:documentSaveVersion(target,text.data,text.length,expected,savedVersion,&primary);
            if (rc==Error::ok) {
                file=target;version=savedVersion;ed.bind(file);uncertain=false;
                text.dirty=false;
                status="Saved";
                api->log("SAVED "); api->log(file.text()); api->log("\r\n");
            } else if(rc==Error::conflict) {
                // Never refresh expected version implicitly or discard edits.
                TuiDialog prompt{"Save conflict","File changed or was removed on disk.", "Keep edits. F4 saves a copy; F3 reloads.", "Keep",nullptr,0,0};
                ed.report("SAVE CONFLICT ",target.text());
                ed.dialog(prompt,"EDITOR CONFLICT WARNING\r\n");
                status="Save conflict - edits kept. F4 Save as a copy.";
            } else {
                if (rc==Error::recovery) {
                    api->log("PRIMARY "); api->log(api->fs.describe(primary)); api->log("\r\n");
                    uncertain=true;
                }
                status=api->fs.describe(rc);
                api->log("ERROR "); api->log(status); api->log("\r\n");
            }
        } else if (key==K_ENTER || key==K_TAB || (key>=32 && key<127)) {
            const size_t n=key==K_ENTER?2:1;
            const size_t kept=text.length-text.selectionBytes();
            if(n>SIZE_MAX-kept || !storage.reserve(kept+n,text.length))status="Not enough memory; edits kept";
            else {text.data=storage.data;text.capacity=storage.capacity;text.insert(key==K_ENTER?'\n':key==K_TAB?'\t':char(key));status="Unsaved changes";}
        }
    }
}
#ifdef OS_USER_DOCUMENT
extern "C" void app_main(unsigned) {os::app::runDocument(documentMain);}
#endif
