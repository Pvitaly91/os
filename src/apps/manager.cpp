#include "core/program.hpp"
#include "apps/desktop_items.hpp"
#include "apps/file_open.hpp"
#include "apps/association_api.hpp"
#include "apps/double_click.hpp"
#include "apps/file_icons.hpp"
#include "core/api_error.hpp"
#include <string.h>
#ifndef OS_USER_DOCUMENT
#include <chrono>
#endif

namespace {
using namespace os;
using namespace os::app;
const Services* api;
void screen(int x,int y,int w,unsigned color,const char* s) { api->conio->field(x,y,w,color,s); }
uint8_t cyrillic(uint8_t a,uint8_t b) { return api->conio->glyph(a,b); }
int get_key() { return api->conio->event(nullptr); }
void serial(const char* s) { api->log(s); }
constexpr unsigned Rows=16;
using icons::FileIcon;
uint32_t clickTicks(){
#ifdef OS_USER_DOCUMENT
    return user::ticks();
#else
    using namespace std::chrono;
    return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()/10);
#endif
}
struct Drive {
    char letter;
    Space space;
    Error error;
};
struct Listing : TuiList {
    Path path; // The empty path is the virtual drive list, not a FatFs path.
    Entry entries[Rows];
    FileIcon icons[Rows];
    Drive drives[26];
    unsigned rows=Rows;
    Space space;
    Error error;
    bool atDrives() const { return !path.drive(); }
    const Entry* selection() const {
        if (atDrives() || error!=Error::ok || cursor<top || cursor>=count || cursor-top>=rows)
            return nullptr;
        return &entries[cursor-top];
    }
    const Drive* selectedDrive() const {
        return atDrives() && cursor<count ? &drives[cursor] : nullptr;
    }
};
struct Manager {
    Storage fs;
    Listing list;
    Browser* state;
    const char* status;
    bool mouse;
    GuiWindow* window;
};
void line(const char* action,const char* detail) {
    serial(action); serial(" "); serial(detail); serial("\r\n");
}
void attributes(const Entry& entry,char (&flags)[5]) {
    flags[0]=entry.hidden?'H':'-';
    flags[1]=entry.system?'S':'-';
    flags[2]=entry.readOnly?'R':'-';
    flags[3]=entry.archive?'A':'-';
    flags[4]=0;
}
// UI safeguard, independent of FAT attribute bits.
bool protectSystem(Manager& m,const Path& folder) {
    if (!systemPath(folder)) return false;
    m.status="System folder protected";
    line("BLOCKED",m.status);
    return true;
}
// Render full 64-bit sizes; derive the remainder without a 64-bit mod helper.
void number(int x,int y,unsigned width,unsigned color,FileSize n) {
    char s[21];
    char* p=s+20;
    *p=0;
    do {
        FileSize q=n/10;
        *--p=char('0'+unsigned(n-((q<<3)+(q<<1))));
        n=q;
    } while (n);
    if (unsigned(s+20-p)>width) { screen(x,y,width,color,">"); return; }
    while (p>s && unsigned(s+20-p)<width) *--p=' ';
    screen(x,y,width,color,p);
}
// F2 shows the exact byte escapes even for look-alike Latin/Cyrillic letters.
// Only original UTF-8 names, never labels, are passed back to the filesystem.
unsigned escaped(char* out, const char* src, bool raw) {
    const char* hex="0123456789ABCDEF";
    unsigned n=0;
    while (*src) {
        unsigned char c=(unsigned char)*src++;
        uint8_t glyph=raw ? 0 : cyrillic(c,(uint8_t)*src);
        if (glyph) { out[n++]=char(glyph); ++src; continue; }
        if (c>=32 && c<127 && c!='~') out[n++]=char(c);
        else { out[n++]='~'; out[n++]=hex[c>>4]; out[n++]=hex[c&15]; }
    }
    out[n]=0;
    return n;
}
void label(int x,int y,unsigned width,unsigned color,const char* text) {
    char display[PathCapacity*3];
    if (escaped(display,text,false)>width) display[width-1]='>';
    screen(x,y,width,color,display);
}

void driveName(char letter,char (&name)[4]) {
    name[0]=letter; name[1]=':'; name[2]='\\'; name[3]=0;
}
void choosePage(Listing& p) {
    ui_navigate(&p,int(p.rows),0,-1);
}
void refresh(Manager& m) {
    auto& p=m.list;
    p.count=0;
    if (p.atDrives()) {
        p.error=Error::ok;
        const uint32_t mask=m.fs.mountedMask();
        for (unsigned i=0;i<26;++i) if (mask&(uint32_t(1)<<i)) {
            Drive& d=p.drives[p.count++];
            d.letter=char('A'+i);
            d.space={};
            d.error=m.fs.space(d.letter,d.space);
        }
        choosePage(p);
        return;
    }
    p.error=m.fs.space(p.path.drive(),p.space);
    if (p.error!=Error::ok) return;
    p.error=m.fs.list(p.path,[](void* ctx,const Entry& item) {
        Listing& p=*static_cast<Listing*>(ctx);
        if (p.count>=p.top && p.count-p.top<Rows) p.entries[p.count-p.top]=item;
        ++p.count;
        return true;
    },&p);
    const unsigned oldTop=p.top;
    choosePage(p);
    if (p.error!=Error::ok)return;
    if (p.top!=oldTop){refresh(m);return;}
    // Resolve only on directory refresh, not during every repaint.
    if(m.window)for(unsigned i=0;i<Rows && p.top+i<p.count;++i)p.icons[i]=icons::fileIcon(m.fs,p.path,p.entries[i]);
}
// Restore a selected basename after returning from a folder or a staged save.
void restore(Manager& m,const Path& selected) {
    auto& p=m.list;
    if (p.atDrives() || p.error!=Error::ok || !selected.drive()) return;
    Path parent;
    if (selected.child("..",parent)!=Error::ok || !file_open::same(parent.text(),p.path.text())) return;
    if (p.selection() && file_open::same(p.selection()->name,selected.name())) return;
    Entry actual{};
    if(m.fs.stat(selected,actual)!=Error::ok)return;
    struct Search { const char* name; unsigned index; bool found; } s{actual.name,0,false};
    Error e=m.fs.list(p.path,[](void* ctx,const Entry& item) {
        auto& search=*static_cast<Search*>(ctx);
        if (!strcmp(item.name,search.name)) { search.found=true; return false; }
        ++search.index;
        return true;
    },&s);
    if (e==Error::ok && s.found) {
        p.cursor=s.index;
        choosePage(p);
        refresh(m);
    }
}
void reportSelection(const Listing& p) {
    if (const auto* d=p.selectedDrive()) {
        char name[4]; driveName(d->letter,name);
        name[2]=0;
        line("SELECT",name);
    } else if (const auto* entry=p.selection()) line("SELECT",entry->name);
}
void reportLocation(const Listing& p) {
    if (!p.atDrives()) { line("OPEN",p.path.text()); return; }
    line("OPEN","Drives");
    for (unsigned i=0;i<p.count;++i) {
        char name[4]; driveName(p.drives[i].letter,name);
        name[2]=0;
        serial("DRIVE "); serial(name); serial(" ");
        serial(p.drives[i].error==Error::ok ? p.drives[i].space.type : api->fs.describe(p.drives[i].error));
        serial("\r\n");
    }
}
using Rect=GdiRect;
struct FileLayout {
    Rect frame,sidebar,list,header,toolbar,location,status;
    int rowHeight,navStep;
    unsigned rows;
    explicit FileLayout(const GuiWindow& w):frame(w.frame) {
        const auto r=frame;
        toolbar={r.x+9,r.y+35,r.w-18,25};
        location={r.x+9,r.y+67,r.w-18,23};
        sidebar={r.x+9,r.y+97,110,r.h-139};
        header={r.x+125,r.y+97,r.w-134,22};
        rows=unsigned((r.h-151)/22);
        if (rows>Rows) rows=Rows;
        if(!rows)rows=1;
        rowHeight=(r.h-151)/int(rows);
        navStep=sidebar.h>=272?27:(sidebar.h-48)/8;
        list={header.x,header.y+header.h,header.w,rowHeight*int(rows)};
        status={r.x+9,r.y+r.h-30,r.w-18,22};
    }
    Rect tool(int i) const { int step=toolbar.w/7; return {toolbar.x+i*step,toolbar.y,step-4,toolbar.h}; }
    Rect row(unsigned i) const {return {list.x,list.y+int(i)*rowHeight,list.w,rowHeight};}
    Rect nav(unsigned i) const {return {sidebar.x+5,sidebar.y+28+int(i)*navStep,sidebar.w-10,navStep-3};}
};
void decimal(char (&s)[21],FileSize n) {
    char temp[21]; unsigned i=0;
    do { FileSize q=n/10; temp[i++]=char('0'+unsigned(n-(q*10))); n=q; } while(n);
    unsigned j=0; while(i) s[j++]=temp[--i]; s[j]=0;
}
void itemIcon(const OsGdi& d,int x,int y,FileIcon kind,bool link=false) {icons::drawFileIcon(d.fill,x,y,kind,22,link);}
void drawGraphic(Manager& m) {
    const auto& d=*api->gdi; const auto& p=m.list; const auto& w=*m.window;
    FileLayout l(w); const unsigned ink=0x253b50,muted=0x546a7d;
    api->gui->begin(m.window);
    const char* actions[]={"Up","Open","View","Edit","Copy","Paste","New folder"};
    const Entry* e=p.selection();
    Path selected;const bool app=e && !e->directory && p.path.child(e->name,selected)==Error::ok && desktop::launchable(selected);
    Path target;const bool associated=e && !e->directory && associations::resolve(e->name,target);
    const bool text=e && !e->directory && (file_open::text(e->name)||(associated&&file_open::same(target.text(),associations::Editor)));
    bool available[]={!p.atDrives(),p.count!=0,associated,text||app,e&&!e->directory,m.state->clipboard.drive()!=0,!p.atDrives()};
    for(int i=0;i<7;++i) api->gui->button(l.tool(i),i==3 && app?"Link+":i==6 && l.tool(i).w<110?"Folder+":actions[i],available[i]);
    d.paint(l.location,0xffffff);
    d.caption(l.location.x+6,l.location.y+4,48,muted,"Path:");
    d.label(l.location.x+56,l.location.y+4,l.location.w-62,ink,p.atDrives()?"Drives":p.path.text());
    d.paint(l.sidebar,0xe3ebf2);
    d.text(l.sidebar.x+8,l.sidebar.y+9,muted,"Locations");
    api->gui->button(l.nav(0),"All drives",1);
    unsigned pos=1; uint32_t mask=m.fs.mountedMask();
    for(unsigned i=0;i<26 && pos<=4;++i) if(mask&(uint32_t(1)<<i)) {
        char name[4]; driveName(char('A'+i),name); name[2]=0;
        Rect q=l.nav(pos++); api->gui->button(q,name,p.path.drive()!=char('A'+i));
        if(i==2) d.text(q.x+30,q.y+(q.h-GUI_FONT_H)/2,muted,"System");
    }
    api->gui->button(l.nav(5),"Desktop",1);
    api->gui->button(l.nav(6),"Prev page",p.top!=0);
    api->gui->button(l.nav(7),"Next page",p.top+p.rows<p.count);
    d.paint(l.header,0xcbd9e6); d.paint(l.list,0xffffff);
    int x=l.list.x, end=x+l.list.w;
    int sizeX=end-188,attrX=end-42;
    int fsX=x+112,totalX=end-180,freeX=end-86;
    d.text(x+7,l.header.y+4,ink,p.atDrives()?"Drive":"Name");
    if(p.atDrives()) {
        d.text(fsX,l.header.y+4,ink,"Type");
        d.text(totalX,l.header.y+4,ink,"Total MiB"); d.text(freeX,l.header.y+4,ink,"Free MiB");
    } else { d.text(sizeX,l.header.y+4,ink,"Size (bytes)"); d.text(attrX,l.header.y+4,ink,"Attr"); }
    if(p.error!=Error::ok) d.caption(x+8,l.list.y+8,l.list.w-16,0xa03540,m.fs.describe(p.error));
    else if(!p.count) d.text(x+8,l.list.y+8,muted,"No items");
    else for(unsigned i=0;i<p.rows && p.top+i<p.count;++i) {
        Rect r=l.row(i); unsigned idx=p.top+i; bool selected=idx==p.cursor;
        d.paint(r,selected?0xc1e1f2:i%2?0xf1f5f8:0xffffff);
        if(selected) d.fill(r.x,r.y,3,r.h,0x327da7);
        int y=r.y+(r.h-GUI_FONT_H)/2, iy=r.y+(r.h-22)/2;
        char n[21];
        if(p.atDrives()) {
            const auto& drive=p.drives[idx]; char name[4]; driveName(drive.letter,name); name[2]=0;
            itemIcon(d,x+7,iy,FileIcon::Drive); d.text(x+34,y,ink,name);
            if(drive.error==Error::ok) {
                d.text(fsX,y,ink,drive.space.type);
                decimal(n,drive.space.capacity>>20); d.caption(totalX,y,90,ink,n);
                decimal(n,drive.space.free>>20); d.caption(freeX,y,82,ink,n);
            } else d.caption(fsX,y,end-fsX-4,ink,m.fs.describe(drive.error));
        } else {
            const auto& entry=p.entries[i]; itemIcon(d,x+7,iy,p.icons[i],icons::isShortcut(entry));
            d.label(x+34,y,sizeX-x-39,ink,entry.name);
            if(entry.directory) d.text(sizeX,y,muted,"Folder");
            else {decimal(n,entry.size); d.caption(sizeX,y,145,ink,n);}
            char flags[5]; attributes(entry,flags); d.text(attrX,y,muted,flags);
        }
    }
    char count[21]; decimal(count,p.count); d.text(l.sidebar.x+8,l.sidebar.y+l.sidebar.h-15,muted,count);
    d.text(l.sidebar.x+58,l.sidebar.y+l.sidebar.h-15,muted,p.count==1?"item":"items");
    d.paint(l.status,0xe3ebf2);
    if(*m.status) d.caption(l.status.x+6,l.status.y+4,l.status.w-12,ink,m.status);
    else if(m.state->clipboard.drive()) d.label(l.status.x+6,l.status.y+4,l.status.w-12,ink,m.state->clipboard.text());
    else if(e) d.label(l.status.x+6,l.status.y+4,l.status.w-12,ink,e->name);
    else d.text(l.status.x+6,l.status.y+4,muted,"Double-click an item to open");
    api->gui->present(m.window);
}
void draw(Manager& m) {
    if(m.window) {drawGraphic(m); return;}
    const auto& p=m.list;
    const bool root=p.atDrives();
    screen(0,0,80,0x07,"  OS   /   FILE MANAGER                                   F8 Settings  F9 Shell");
    screen(0,1,80,0x30,"");
    label(2,1,63,0x30,root?"Drives":p.path.text());
    number(65,1,6,0x30,p.count);
    screen(72,1,8,0x30,root?(p.count==1?"drive":"drives"):(p.count==1?"item":"items"));
    screen(0,2,80,0x17,root?"  Select a drive to open":"  Backspace to parent / drives");
    if (p.count>Rows) screen(40,2,40,0x1b,"PgUp/PgDn Page    Home/End First/Last");
    screen(0,3,80,0x1b,root?"   Drive       File system      Total (MiB)      Free (MiB)      Status":
                              "    No   Name                                               Size (bytes) Attr");
    for (unsigned i=0;i<Rows;++i) {
        const unsigned idx=p.top+i,y=4+i;
        const unsigned color=api->tui->listRow(y,idx==p.cursor && idx<p.count);
        if (p.error!=Error::ok || idx>=p.count) continue;
        if (root) {
            const auto& d=p.drives[idx];
            char name[4]; driveName(d.letter,name); name[2]=0;
            screen(3,y,6,color,name);
            if (d.error==Error::ok) {
                screen(15,y,13,color,d.space.type);
                number(31,y,12,color,d.space.capacity>>20);
                number(48,y,12,color,d.space.free>>20);
                screen(65,y,14,color,d.letter=='C'?"System":"Ready");
            } else {
                screen(15,y,48,color,api->fs.describe(d.error));
                screen(65,y,14,color,"Unavailable");
            }
        } else {
            const auto& entry=p.entries[i];
            number(1,y,6,color,idx+1);
            label(9,y,43,color,entry.name);
            char flags[5]; attributes(entry,flags);
            if (entry.directory) screen(54,y,20,color,"               <DIR>");
            else number(54,y,20,color,entry.size);
            screen(75,y,4,color,flags);
        }
    }
    screen(0,20,80,0x13,"");
    if (p.error!=Error::ok) screen(2,20,76,0x1e,m.fs.describe(p.error));
    else if (!root) {
        screen(2,20,12,0x1b,p.space.type);
        screen(12,20,6,0x1b,"Free");
        api->tui->progress(18,20,20,p.space.free,p.space.capacity);
        number(39,20,14,0x1f,p.space.free>>20);
        screen(53,20,3,0x1b," / ");
        number(56,20,14,0x1f,p.space.capacity>>20);
        screen(72,20,6,0x1b,"MiB");
    } else if (!p.count) screen(2,5,76,0x1e,"No mounted drives");
    screen(0,21,80,0x07,"");
    if (m.state->clipboard.drive()) {
        screen(2,21,11,0x0e,"Clipboard:");
        label(13,21,66,0x0f,m.state->clipboard.text());
    } else if (const auto* entry=p.selection()) {
        screen(2,21,10,0x07,"Selected");
        label(12,21,67,0x0f,entry->name);
    }
    screen(0,22,80,0x0e,m.status);
    screen(0,23,80,0x07," Enter Open  Backspace Parent  Esc Exit  D Desktop  L Shortcut  Del Remove");
    screen(0,24,80,0x30," F2 Path  F3 View  F4 Edit  F5 Copy  F6 Paste  F7 Folder  F10 Sync & exit");
}
Rect modal(Manager& m,const char* title) {
    const auto& d=*api->gdi; const Rect w=m.window->frame;
    Rect r{w.x+14,w.y+34,w.w-28,w.h-48};
    d.paint(r,0xf5f8fb); d.paint({r.x,r.y,r.w,26},0x304e69);
    d.caption(r.x+9,r.y+8,r.w-18,0xffffff,title);
    return r;
}
Rect modalClose(Rect r) { return {r.x+r.w-80,r.y+r.h-30,72,23}; }
Rect modalPage(Rect r,int n) { return {r.x+10+n*100,r.y+r.h-30,94,23}; }
int modalEvent(Rect r) {
    for(;;) {
        Pointer p{}; int k=api->event(&p);
        if(k!=K_POINTER) return k;
        if(!(p.pressed&1)) continue;
        if(modalClose(r).contains(p.x,p.y)) return K_ESC;
        if(modalPage(r,0).contains(p.x,p.y)) return K_UP;
        if(modalPage(r,1).contains(p.x,p.y)) return K_DOWN;
    }
}
void inspect(Manager& m,const Path& path) {
    char text[PathCapacity*3];
    unsigned len=escaped(text,path.text(),true);
    unsigned start=0;
    for (;;) {
        if(m.window) {
            if(m.window->managed){draw(m);api->gui->overlay(m.window);}
            const auto& d=*api->gdi; Rect r=modal(m,"Full path - ~HH is one escaped UTF-8 byte");
            unsigned cols=unsigned((r.w-20)/GUI_FONT_W), rows=unsigned((r.h-68)/18);
            for(unsigned i=0;i<rows && start+i*cols<len;++i) {
                char one[256]; unsigned j=0,off=start+i*cols;
                while(j<cols && j<255 && off+j<len) {one[j]=text[off+j]; ++j;} one[j]=0;
                d.text(r.x+10,r.y+34+int(i)*18,0x253b50,one);
            }
            api->gui->button(modalClose(r),"Close",1);
            api->gui->button(modalPage(r,0),"Prev page",start!=0);
            api->gui->button(modalPage(r,1),"Next page",start+cols*rows<len);
            if(m.window->managed)api->gui->present(m.window);
            int k=modalEvent(r);
            if(k==K_ESC || k==K_ENTER || k==K_F2) return;
            if(k==K_UP && start) start-=cols*rows;
            if(k==K_DOWN && start+cols*rows<len) start+=cols*rows;
            continue;
        }
        screen(0,0,80,0x30,"  FULL PATH     ~HH is one escaped UTF-8 byte");
        for (unsigned i=0;i<23;++i) {
            unsigned off=start+i*78;
            screen(0,i+1,80,0x1f,"");
            if (off<len) screen(1,i+1,78,0x1f,text+off);
        }
        screen(0,24,80,0x30,"  Up / Down Pages     Esc Close");
        int k=get_key();
        if (k==K_ESC || k==K_ENTER || k==K_F2) return;
        if (k==K_UP && start) start-=78*23;
        if (k==K_DOWN && start+78*23<len) start+=78*23;
    }
}
void drawPrompt(Manager& m,const TuiDialog& p) {
    if (m.window) api->gui->dialog(m.window,&p);
    else api->tui->dialog(&p);
}
int readPrompt(Manager& m,TuiDialog& p) {
    return m.window ? api->gui->readDialog(m.window,&p) : api->tui->readDialog(&p,m.mouse);
}
void newFolder(Manager& m) {
    char name[65]{};
    TuiEdit edit{name,sizeof name,0,1};
    TuiDialog prompt{"New folder","Folder name",nullptr,"Create",&edit,0,1};
    drawPrompt(m,prompt);
    serial("F7 input\r\n");
    if (readPrompt(m,prompt)!=TUI_ACCEPT) {
        serial("F7 cancelled\r\n"); return;
    }
    Path dst;
    Error e=m.list.path.child(name,dst);
    if (e==Error::ok && (!strcmp(name,".") || !strcmp(name,".."))) e=Error::invalid;
    if (e==Error::ok) e=m.fs.mkdir(dst);
    m.status=e==Error::ok?"Folder created":api->fs.describe(e);
    line(e==Error::ok?"MKDIR":"ERROR",e==Error::ok?dst.text():m.status);
    refresh(m);
    if (e==Error::ok) restore(m,dst);
}
void newShortcut(Manager& m,const Path& target){
    if(!desktop::launchable(target)){m.status="Select a launchable .app file";return;}
    char name[NameCapacity]{};const size_t n=strlen(target.name())-4;memcpy(name,target.name(),n);
    TuiEdit edit{name,sizeof name,unsigned(n),1};
    TuiDialog prompt{"Create desktop shortcut","Shortcut name (without .lnk)",target.text(),"Create",&edit,0,1};
    drawPrompt(m,prompt);serial("SHORTCUT INPUT\r\n");
    if(readPrompt(m,prompt)!=TUI_ACCEPT){m.status="Cancelled";return;}
    const size_t len=strlen(name);
    if(!len || len+4>=sizeof name || strchr(name,'\\') || strchr(name,'/') || !strcmp(name,".") || !strcmp(name,"..")){m.status="Invalid shortcut name";return;}
    if(!desktop::shortcut(name))memcpy(name+len,".lnk",5);
    Path link;auto rc=desktop::itemPath(name,link);if(rc==Error::ok)rc=desktop::createShortcut(m.fs,target,link);
    m.status=rc==Error::ok?"Desktop shortcut created":m.fs.describe(rc);
    line(rc==Error::ok?"SHORTCUT CREATED":"SHORTCUT BLOCKED",rc==Error::ok?link.text():m.status);
}
void removeItem(Manager& m,const Path& target){
    if(systemPath(target) || desktop::same(target.text(),desktop::Folder)){m.status="System or desktop folder protected";return;}
    if(!m.fs.remove){m.status="Remove unavailable";return;}
    TuiDialog prompt{"Remove item","Permanently remove selected item?",target.text(),"Remove",nullptr,0,0};
    drawPrompt(m,prompt);line("REMOVE CONFIRM",target.text());
    if(readPrompt(m,prompt)!=TUI_ACCEPT){m.status="Cancelled";return;}
    const auto rc=m.fs.remove(target);m.status=rc==Error::ok?"Item removed":m.fs.describe(rc);
    line(rc==Error::ok?"REMOVED":"REMOVE BLOCKED",rc==Error::ok?target.text():m.status);refresh(m);
}
void paste(Manager& m) {
    auto& p=m.list;
    const Path& src=m.state->clipboard;
    if (!src.drive()) { m.status="Clipboard is empty. Select a file and press F5."; return; }
    if (p.atDrives()) { m.status="Open the destination folder first"; return; }
    if (p.error!=Error::ok) { m.status=m.fs.describe(p.error); return; }
    if (protectSystem(m,p.path)) return;
    Path dest;
    Error primary=Error::ok;
    Error e=p.path.child(src.name(),dest);
    if (e==Error::ok && file_open::same(src.text(),dest.text())) {
        m.status="Source and destination are the same file";
        line("BLOCKED",m.status);
        return;
    }
    if (e==Error::ok) e=m.fs.copy(src,dest,Replace::no,&primary);
    if (e==Error::exists) {
        for (;;) {
            TuiDialog confirm{"Copy file","Replace the existing file?",dest.text(),
                              "Replace",nullptr,TUI_INSPECT_PATH,0};
            drawPrompt(m,confirm);
            line("CONFIRM",dest.text());
            const int reply=readPrompt(m,confirm);
            if (reply==TUI_ACCEPT) break;
            if (reply==TUI_INSPECT) {
                line("INSPECT",dest.text());
                inspect(m,dest); draw(m); continue;
            }
            m.status="Cancelled";
            line("CANCEL",dest.text());
            return;
        }
        e=m.fs.copy(src,dest,Replace::yes,&primary);
    }
    if (e==Error::ok) {
        m.status="File copied";
        serial("COPY "); serial(src.text()); line(" ->",dest.text());
    } else {
        m.status=api->fs.describe(e);
        if (e==Error::recovery) line("PRIMARY",api->fs.describe(primary));
        line("ERROR",m.status);
    }
    refresh(m);
    if (e==Error::ok) restore(m,dest);
}
void openPath(Manager& m,const Path& dst,bool restoreChild=false) {
    auto& p=m.list;
    Path old=p.path;
    unsigned oldCursor=p.cursor;
    p.path=dst;
    p.cursor=p.top=0;
    refresh(m);
    if (p.error!=Error::ok) {
        m.status=m.fs.describe(p.error);
        line("ERROR",m.status);
        p.path=old;
        // Restore the original cursor and page before reading the old directory again.
        p.cursor=oldCursor; p.top=oldCursor/p.rows*p.rows;
        refresh(m);
        return;
    }
    if (p.atDrives() && old.drive()) {
        for (unsigned i=0;i<p.count;++i) if (p.drives[i].letter==old.drive()) {
            p.cursor=i; choosePage(p); break;
        }
    } else if (restoreChild) restore(m,old);
    reportLocation(p);
}
void handle(Manager& m,int key,const Pointer* pointer) {
    auto& p=m.list;
    m.status="";
    const unsigned old=p.top;
    if (p.error==Error::ok && (m.window ? ui_navigate(&p,int(p.rows),key,pointer->row) :
        api->tui->navigate(&p,4,Rows,key,pointer))) {
        if (p.top!=old && !p.atDrives()) refresh(m);
        reportSelection(p);
        return;
    }
    if (key==K_F6) { paste(m); return; }
    if(key=='d' || key=='D'){Path dst;Path::parse(desktop::Folder,dst);openPath(m,dst);return;}
    if (p.atDrives()) {
        if (key==K_ENTER) {
            const auto* d=p.selectedDrive();
            if (!d) return;
            char name[4]; driveName(d->letter,name);
            Path dst;
            if (Path::parse(name,dst)==Error::ok) openPath(m,dst);
        } else if (key==K_F5 || key==K_F7 || key==K_F2 || key==K_F3)
            m.status="Open a drive first";
        return;
    }
    if (key==K_BACK) {
        Path dst;
        if (p.path.root()) openPath(m,dst);
        else if (p.path.child("..",dst)==Error::ok) openPath(m,dst,true);
        return;
    }
    if (p.error!=Error::ok) { m.status=api->fs.describe(p.error); return; }
    if (key==K_F7) {
        if (!protectSystem(m,p.path)) newFolder(m);
        return;
    }
    const Entry* entry=p.selection();
    if (!entry) return;
    Path dst;
    Error e=p.path.child(entry->name,dst);
    if (e!=Error::ok) { m.status=api->fs.describe(e); return; }
    if(key=='l' || key=='L'){newShortcut(m,dst);return;}
    if(key==K_DELETE){removeItem(m,dst);return;}
    if (key==K_ENTER && entry->directory) openPath(m,dst);
    else if (key==K_F2) {
        char flags[5]; attributes(*entry,flags);
        line("INFO",dst.text());
        line("ATTR",flags);
        inspect(m,dst);
    } else if (entry->directory) m.status="Select a file";
    else if (key==K_F5) {
        m.state->clipboard=dst;
        m.status="Copied path. Open destination and press F6.";
        line("CLIPBOARD",dst.text());
    }
}
}

#ifdef OS_USER_DOCUMENT
#include "document_api.hpp"
#include "file_dialog_api.hpp"
static os::app::Action documentMain(
#else
extern "C" os::app::Action app_main(
#endif
const os::app::Services* services,os::app::Session& session) {
    using namespace os;
    using namespace os::app;
    if (!accepts(services) || !services->fs.mountedMask) return Action::Rejected;
    api=services;
    Manager m{};
    m.fs=api->fs;
    m.mouse=session.mode.width!=0;
    GuiWindow native{};
    auto prepareWindow=[&]() {
        if (!nativeWindow(*api,session,module::Id::Manager)) return acceptsText(api);
        if (!api->gui->open(&native,&session.filesWindow,session.mode,session.prefs.accent,"File manager",480,336))
            return false;
        m.window=&native;
        m.list.rows=FileLayout(native).rows;
        serial(native.cached?"FILES GUI CACHED\r\n":"FILES GUI DIRECT\r\n");
        serial("FILES GUI READY\r\n");
        return true;
    };
    if (!prepareWindow()) return Action::Rejected;
    auto& state=session.browser;
    m.state=&state;
    auto& p=m.list;
    p.path=state.directory;
    p.cursor=state.cursor;
    p.top=p.cursor/p.rows*p.rows;
    refresh(m);
    restore(m,state.selected);
    m.status=session.notice ? session.notice : native.managed ? "Ready    F1 Ring 3 window" : "Ready";
    draw(m);
    reportLocation(p);
    serial("READY\r\n");
#ifdef OS_USER_DOCUMENT
    auto chooseUnknown=[&](const Path& path,Path& target)->bool{
        const char* suffix=nullptr;for(const char* at=path.name();*at;++at)if(*at=='.')suffix=at;
        if(suffix && associations::reserved(suffix)){m.status="Protected or executable file type";return false;}
        user::ModalResponse answer{};line("OPEN WITH",path.text());
        uint32_t error;const int code=user::showOpenWith(path.text(),answer,&error);
        if(code!=user::FileDialogAccept || Path::parse(answer.path,target)!=Error::ok){
            m.status=code==user::FileDialogError?user::apiError(error):"Open cancelled";return false;
        }
        if(answer.option){
            const user::AssociationSetRequest r{user::address(path.name()),user::address(target.text())};
            if(user::invoke(user::Call::AssociationSet,user::address(&r))!=user::Ok){
                m.status="Cannot save default; opening once";line("OPEN WITH DEFAULT FAILED",path.text());
            }else line("OPEN WITH ALWAYS",target.text());
        }else line("OPEN WITH ONCE",target.text());
        return true;
    };
    if(session.openAssociated){
        session.openAssociated=false;Path target;
        const bool executable=file_open::portable(state.selected);
        if(executable)target=state.selected;
        if(native.managed && (executable||associations::resolve(state.selected.name(),target)||chooseUnknown(state.selected,target))){
            const auto rc=executePath(target,executable?Path{}:state.selected);
            if(rc==user::Ok)return Action::Shell;
            m.status=user::apiError(rc);draw(m);
        } else if(native.managed)return Action::Shell;
    }
#endif
    bool moving=false;
    DoubleClick clicks;
    for (;;) {
        Pointer pointer{};
        int k=m.window ? api->event(&pointer) : session.mode.width ? api->conio->event(&pointer) : get_key();
        if(k==K_POINTER)clicks.observe(pointer);
        else clicks.reset();
        if (m.window) {
            if(k==K_F1 && native.managed) {
                if(!api->tasks->startBackground(module::Id::Window)) {
                    m.status="Cannot open Ring 3 window"; draw(m);
                }
                continue;
            }
            if(k==K_WINDOW_REFRESH) {
                refresh(m); draw(m); serial("WINDOW Files\r\n"); serial("READY\r\n"); continue;
            }
            if (!native.capture) moving=false;
            int op=api->gui->input(&native,k,&pointer);
            if (op==GUI_HANDLED) {
                if(k==K_POINTER && (pointer.pressed&1))clicks.reset();
                continue;
            }
            if (op==GUI_CLOSE) k=K_ESC;
            if (op==GUI_MOVED) {
                clicks.reset();
                if (!native.cached) draw(m);
                if (!moving) serial("FILES GUI MOVED\r\n");
                moving=true;
                continue;
            }
            if (op==GUI_RESIZED || op==GUI_MAXIMIZED || op==GUI_RESTORED) {
                clicks.reset();
                unsigned previous=p.top;
                p.rows=FileLayout(native).rows;
                choosePage(p);
                if (previous!=p.top && !p.atDrives()) refresh(m);
                draw(m);
                if (op==GUI_MAXIMIZED) serial("FILES GUI MAXIMIZED\r\n");
                else if (op==GUI_RESTORED) serial("FILES GUI RESTORED\r\n");
                else if (!moving) serial("FILES GUI RESIZED\r\n");
                moving=true;
                continue;
            }
            if (k==K_POINTER) {
                if(!(pointer.pressed&1))continue;
                FileLayout l(native); int x=pointer.x,y=pointer.y;
                if(!l.list.contains(x,y))clicks.reset();
                if(l.nav(0).contains(x,y)) {openPath(m,Path{}); m.status=""; draw(m); continue;}
                  else if(l.nav(5).contains(x,y)) k='d';
                  else if(l.nav(6).contains(x,y)) k=K_PAGEUP;
                else if(l.nav(7).contains(x,y)) k=K_PAGEDOWN;
                else {
                    unsigned pos=1; uint32_t mask=m.fs.mountedMask(); bool navigated=false;
                    for(unsigned i=0;i<26 && pos<=5;++i) if(mask&(uint32_t(1)<<i)) {
                        if(l.nav(pos++).contains(x,y)) {
                            char name[4]; driveName(char('A'+i),name); Path path;
                            if(Path::parse(name,path)==Error::ok) {m.status=""; openPath(m,path);}
                            navigated=true; break;
                        }
                    }
                    if(navigated) {draw(m);continue;}
                    const int keys[]={K_BACK,K_ENTER,K_F3,K_F4,K_F5,K_F6,K_F7};
                    for(int i=0;i<7;++i) if(l.tool(i).contains(x,y)) k=keys[i];
                    if(k==K_F4){const auto* e=p.selection();Path target;if(e && !e->directory && p.path.child(e->name,target)==Error::ok && desktop::launchable(target))k='l';}
                    if(k==K_POINTER) {
                        if(!l.list.contains(x,y)) continue;
                        pointer.row=(y-l.list.y)/l.rowHeight;
                    }
                }
            }
        }
        if (k==K_F10) return Action::Shutdown;
        if (k==K_POINTER && !(pointer.pressed&1)) continue;
        if(k==K_POINTER){
            const int row=pointer.row-(m.window?0:4);
            if(row>=0 && unsigned(row)<p.rows && p.top+unsigned(row)<p.count && p.error==Error::ok){
                const unsigned index=p.top+unsigned(row);
                if(clicks.press(index,pointer,clickTicks()) && p.cursor==index){
                    k=K_ENTER;
                    serial("FILES DOUBLE CLICK\r\n");
                }
            }else clicks.reset();
        }else clicks.reset();
        const Entry* file=p.selection();
        const bool openFile=(k==K_ENTER || k==K_F3) && file && !file->directory;
        if (openFile || k==K_F4 || k==K_F8 || k==K_F9 || k==K_ESC) {
            const Entry* selected=file;
            Path path;
            const bool valid=selected && p.path.child(selected->name,path)==Error::ok;
            if (openFile && !valid) { m.status="Invalid or too long path"; draw(m); continue; }
            Action child=k==K_F8?Action::Settings:Action::Edit;
            Path associated;
            bool hasAssociation=(openFile||k==K_F4) && valid && associations::resolve(path.name(),associated);
#ifdef OS_USER_DOCUMENT
            // Unknown .app files are independently installed user executables.
            // Images are associated with the demo viewer, never with Editor.
            if(openFile && valid && ((hasAssociation && !file_open::same(associated.text(),associations::Editor)) ||
                (k==K_ENTER && file_open::portable(path)))) {
                if(!native.managed){m.status="This application needs graphics (F9)";draw(m);continue;}
                state.directory=p.path;state.cursor=p.cursor;state.selected=path;
                Path exe=path,doc;
                if(hasAssociation){exe=associated;doc=path;}
                const auto rc=executePath(exe,doc);
                if(rc!=user::Ok){m.status=user::apiError(rc);line("USER APP FAILED",exe.text());line("APP LAUNCH FAILED",m.status);draw(m);}
                continue;
            }
#endif
            if(k==K_ENTER && valid && !selected->directory &&
               (file_open::executable(path.name()) || desktop::shortcut(path.name()))) {
                auto id=file_open::installed(path);
                const bool shortcut=desktop::shortcut(path.name());
                if(shortcut) {
                    Path target;const auto rc=desktop::resolveApplication(m.fs,path,target,id);
                    if(rc!=Error::ok){m.status=m.fs.describe(rc);line("SHORTCUT BLOCKED",path.text());draw(m);continue;}
#ifdef OS_USER_DOCUMENT
                    if(id==module::Id::External){
                        if(!native.managed){m.status="This application needs graphics (F9)";draw(m);continue;}
                        state.directory=p.path;state.cursor=p.cursor;state.selected=path;
                        line("SHORTCUT OPEN",target.text());
                        const auto result=executePath(target,Path{});
                        if(result!=user::Ok){m.status=user::apiError(result);line("APP LAUNCH FAILED",m.status);draw(m);}
                        continue;
                    }
#endif
                }
                if(id==module::Id{}) {
                    m.status="Not an installed executable application";line("EXEC BLOCKED",path.text());draw(m);continue;
                }
                if(module::windowProgram(id) && !native.managed) {
                    m.status="This application needs a graphical window";line("EXEC BLOCKED",path.text());draw(m);continue;
                }
                if(id==module::Id::Manager && !native.managed){openPath(m,Path{});draw(m);continue;}
                state.directory=p.path;state.cursor=p.cursor;state.selected=path;session.viewOnly=false;
                line(shortcut?"SHORTCUT OPEN":"APP OPEN",module::filename(id));
#ifdef OS_USER_DOCUMENT
                const auto rc=executeFile(id);
                state.selected=path;
                if(rc==user::Interrupted)return Action::Shutdown;
                if(rc!=user::Ok) {
                    m.status=user::apiError(rc);
                    line("EXEC FAILED",path.text());
                    if(!native.managed && !module::independentProgram(id) && !prepareWindow())return Action::Rejected;
                    draw(m);continue;
                }
                if(native.managed && (module::windowProgram(id) || !module::independentProgram(id)))continue;
                if(!module::independentProgram(id) && !prepareWindow())return Action::Rejected;
                moving=false;refresh(m);restore(m,state.selected);
                m.status="Application started";draw(m);reportLocation(p);serial("READY\r\n");continue;
#else
                if(module::independentProgram(id)) {
                    const bool started=api->tasks && api->tasks->startBackground && api->tasks->startBackground(id);
                    m.status=started?"Application started":"Cannot start application";draw(m);continue;
                }
                child=desktop::action(id);
                if(id==module::Id::Syscall){session.launchModule=id;return Action::Launch;}
                if(child==Action::Edit)state.selected={};
                return child;
#endif
            }
#ifdef OS_USER_DOCUMENT
            if(openFile && valid && !hasAssociation && native.managed){
                Path target;
                if(!chooseUnknown(path,target)){draw(m);continue;}
                state.directory=p.path;state.cursor=p.cursor;state.selected=path;session.viewOnly=false;
                const auto rc=executePath(target,path);
                if(rc!=user::Ok){m.status=user::apiError(rc);line("OPEN WITH FAILED",target.text());draw(m);}
                continue;
            }
#endif
            if((openFile || k==K_F4) && valid && !selected->directory && !(openFile?hasAssociation:(file_open::text(path.name())||(hasAssociation&&file_open::same(associated.text(),associations::Editor))))) {
                m.status="No file association for this file";
                line("OPEN UNSUPPORTED",path.text());draw(m);continue;
            }
            if (k==K_F4) {
                if (!valid || selected->directory) { m.status="Select a file"; draw(m); continue; }
                if (protectSystem(m,p.path)) { draw(m); continue; }
            }
            state.directory=p.path;
            state.cursor=p.cursor;
            state.selected=valid ? path : Path{};
            session.viewOnly=k==K_F3;
            if (k==K_F9 || k==K_ESC)
                return k==K_F9 || session.mode.width ? Action::Shell : Action::Home;
            if (!api->tasks) return child; // synchronous host without a context switch
            if(native.managed) {
                if(child==Action::Edit && api->tasks->startWindow) {
#ifdef OS_USER_DOCUMENT
                    const auto rc=startDocumentWindowResult();
                    if(rc!=user::Ok){m.status=user::apiError(rc);line("APP LAUNCH FAILED",m.status);draw(m);}
#else
                    if(!api->tasks->startWindow()){m.status="Cannot open window (resources or document already open)"; draw(m);}
#endif
                    continue;
                }
                if(api->tasks->launchAndWait(child)==Action::Rejected) {
                    m.status="Cannot open Settings (resources or already open)";draw(m);
                } else {
                    refresh(m);restore(m,state.selected);draw(m);reportLocation(p);serial("READY\r\n");
                }
                continue;
            }
            const Action reply=api->tasks->launchAndWait(child);
            if (reply==Action::Shutdown) return reply;
            // This is the same stack and listing. The child may have saved a
            // file, changed the accent or repainted the shared graphics planes.
            if (!prepareWindow()) return Action::Rejected;
            moving=false;
            refresh(m);
            restore(m,state.selected);
            m.status=session.notice ? session.notice :
                     reply==Action::Rejected ? "Application unavailable" : "Ready";
            draw(m);
            reportLocation(p);
            serial("READY\r\n");
            continue;
        }
        handle(m,k,&pointer);
        draw(m);
    }
}
#ifdef OS_USER_DOCUMENT
extern "C" void app_main(unsigned) {os::app::runDocument(documentMain);}
#endif
