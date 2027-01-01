#include "core/program.hpp"
#include "apps/desktop_items.hpp"
#include "apps/desktop_scene.hpp"
#include "apps/file_open.hpp"
#include "apps/association_api.hpp"
#include "apps/double_click.hpp"
#include "apps/scroll_api.hpp"
#include "apps/file_icons.hpp"
#include "apps/files_toolbar.hpp"
#include "apps/ui_theme.hpp"
#include "apps/ui_transition.hpp"
#include "core/api_error.hpp"
#include <string.h>
#ifdef OS_USER_DOCUMENT
#include "apps/file_clipboard_ui.hpp"
#include "apps/user_libraries.hpp"
#include "apps/file_properties_api.hpp"
#include "apps/file_search_api.hpp"
#include "core/app_registry.hpp"
#include "apps/document_api.hpp"
#include "apps/files_preview.hpp"
#include "apps/preview_client.hpp"
#endif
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
    unsigned rows=Rows;bool manualTop=false;uint32_t removableMask=0;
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
#ifdef OS_USER_DOCUMENT
    FileClipboardUi clipboard;
    FileSelection selection;
    preview::Client preview;
    bool previewEnabled=false;
    unsigned timer=0,oldRow=0;
    Transition transition;
    PointerPulse pulse;
    unsigned enabledTools=0;
#endif
};
#ifdef OS_USER_DOCUMENT
void decimal(char (&s)[21],FileSize n);
void line(const char* action,const char* detail);
Path currentPath(const Listing& p){Path path;if(const auto* e=p.selection())p.path.child(e->name,path);return path;}
unsigned selectionCount(const Manager& m){return m.selection.active?m.selection.count():m.list.selection()?1u:0u;}
void reportGroup(const Manager& m){
    char count[21];decimal(count,selectionCount(m));line("FILES SELECTED",count);
}
#endif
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
    if(p.manualTop){
        p.top=ScrollBar::bound(p.top,p.count,p.rows);
        if(p.cursor<p.top||p.cursor>=p.top+p.rows)p.cursor=p.top;
        return;
    }
    ui_navigate(&p,int(p.rows),0,-1);
}
void refresh(Manager& m) {
    auto& p=m.list;
    p.count=0;
#ifdef OS_USER_DOCUMENT
    const auto removable=user::invoke(user::Call::FileRemovableMask);
    p.removableMask=(removable&~user::FileWatchDrives)?0:removable;
#endif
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
    if (e==Error::ok && s.found) {p.manualTop=false;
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
    Rect frame,sidebar,list,header,toolbar,location,status,pane{};
    int rowHeight,navStep;
    unsigned rows;
    explicit FileLayout(const Manager& m):frame(m.window->frame) {
        const auto r=frame;
        toolbar={r.x+9,r.y+35,r.w-18,25};
        location={r.x+9,r.y+67,r.w-18,23};
        sidebar={r.x+9,r.y+97,124,r.h-139};
        header={r.x+139,r.y+97,r.w-162,22};
        rows=unsigned((r.h-151)/22);
        if (rows>Rows) rows=Rows;
        if(!rows)rows=1;
        rowHeight=(r.h-151)/int(rows);
        navStep=sidebar.h>=272?27:(sidebar.h-48)/8;
#ifdef OS_USER_DOCUMENT
        // Reserve the 14 px scrollbar and a gutter before the pane. At the
        // minimum split width the Name column still fits 19 characters.
        if(m.previewEnabled && r.w>=568){
            int width=header.w*44/100;
            if(width<196)width=196;
            if(width>338)width=338;
            header.w-=width+6;
            pane={header.x+header.w+20,header.y,width,header.h+rowHeight*int(rows)};
        }
#endif
        list={header.x,header.y+header.h,header.w,rowHeight*int(rows)};
        if(theme::aurora())sidebar.h=header.h+list.h;
        status={r.x+9,r.y+r.h-30,r.w-18,22};
    }
    Rect tool(int i) const {
        if(theme::aurora()){
            // Reserve the most room for New folder. Paint and hit testing
            // share these edges down to the 480 px minimum window.
            constexpr int edges[]={0,10,24,38,52,66,81,100};
            const int left=toolbar.w*edges[i]/100;
            return {toolbar.x+left,toolbar.y,toolbar.w*edges[i+1]/100-left,toolbar.h};
        }
        int step=toolbar.w/7;return {toolbar.x+i*step,toolbar.y,step-4,toolbar.h};
    }
    Rect searchButton() const {
        const int width=theme::aurora()?124:108;
        return {location.x+location.w-width,location.y,width,location.h};
    }
    Rect previewButton() const {
        const int width=theme::aurora()?114:104;
        return {searchButton().x-width-4,location.y,width,location.h};
    }
    Rect scrollTrack()const{return {list.x+list.w,list.y,14,list.h};} Rect row(unsigned i) const {return {list.x,list.y+int(i)*rowHeight,list.w,rowHeight};}
    Rect nav(unsigned i) const {return {sidebar.x+5,sidebar.y+28+int(i)*navStep,sidebar.w-10,navStep-3};}
};
void decimal(char (&s)[21],FileSize n) {
    char temp[21]; unsigned i=0;
    do { FileSize q=n/10; temp[i++]=char('0'+unsigned(n-(q*10))); n=q; } while(n);
    unsigned j=0; while(i) s[j++]=temp[--i]; s[j]=0;
}
void itemIcon(const OsGdi& d,int x,int y,FileIcon kind,bool link=false) {
#ifdef OS_USER_DOCUMENT
    user::fileIconDraw(x,y,int(kind),22,link);
#else
    icons::drawFileIcon(d.fill,x,y,kind,22,link);
#endif
}
#ifdef OS_USER_DOCUMENT
// Ctrl+click can leave the cursor on a deselected row. Preview only a
// positive selection with metadata from the current directory snapshot.
const Entry* previewEntry(const Manager& m){
    const auto& p=m.list;
    if(!m.selection.active)return p.selection();
    if(m.selection.count()!=1 || p.atDrives() || p.error!=Error::ok)return nullptr;
    for(unsigned i=0;i<p.rows && p.top+i<p.count;++i){
        Path path;
        if(p.path.child(p.entries[i].name,path)==Error::ok && m.selection.contains(path))return &p.entries[i];
    }
    return nullptr;
}
const char* metadataKind(const Entry& e){
    if(e.directory)return "Folder";
    if(file_open::executable(e.name))return "Application";
    if(file_open::extension(e.name,".LIB"))return "Library";
    if(file_open::extension(e.name,".DRV"))return "Driver";
    if(icons::isShortcut(e))return "Shortcut";
    return nullptr;
}
void syncPreview(Manager& m){
    if(!m.previewEnabled){m.preview.cancel();return;}
    const auto* e=previewEntry(m);
    Path path;
    if(!e || metadataKind(*e) || m.list.path.child(e->name,path)!=Error::ok){m.preview.cancel();return;}
    if(FileLayout(m).pane.w)m.preview.select(path);
    else if(!m.preview.matches(path) || m.preview.pending())m.preview.cancel();
}
void drawPreview(const Manager& m,Rect pane){
    const auto& p=m.list;
    files_preview::Panel panel{*api->gdi,pane};
    auto info=[&](int y,FileSize value,const char* unit){
        char digits[21],text[40];decimal(digits,value);
        const auto len=strlen(digits);
        memcpy(text,digits,len);memcpy(text+len,unit,strlen(unit)+1);
        panel.line(y,text);
    };
    if(const auto* drive=p.selectedDrive()){
        char name[4];driveName(drive->letter,name);
        panel.begin(name,"Drive");
        if(drive->error!=Error::ok){panel.message(m.fs.describe(drive->error),theme::PillErrText);return;}
        panel.line(pane.y+62,drive->space.type,theme::TextPrimary);
        info(pane.y+84,drive->space.capacity>>20," MiB total");
        info(pane.y+104,drive->space.free>>20," MiB free");
        return;
    }
    const auto* e=previewEntry(m);
    if(!e){
        panel.begin(nullptr,nullptr);
        const auto n=selectionCount(m);
        if(n)info(pane.y+61,n,n==1?" item selected":" items selected");
        else panel.message("No selection");
        return;
    }
    const auto* result=m.preview.result();
    const auto* kind=metadataKind(*e);
    panel.begin(e->name,kind?kind:result?result->info.label:nullptr);
    if(!e->directory)info(panel.bottom()-22,result?result->info.fileBytes:e->size," bytes");
    if(kind){
        panel.message(kind);
        char flags[5];attributes(*e,flags);panel.line(panel.bottom()-40,flags);
        return;
    }
    if(m.preview.pending()){panel.message("Loading...");return;}
    const auto status=m.preview.status();
    if(result && result->info.width && result->info.height){
        char w[21],h[21],size[32];
        decimal(w,result->info.width);decimal(h,result->info.height);
        const auto n=strlen(w);
        memcpy(size,w,n);memcpy(size+n," x ",3);memcpy(size+n+3,h,strlen(h)+1);
        panel.line(panel.bottom()-40,size,theme::TextPrimary);
    }
    if(status!=format::Status::Ok || !result){panel.message(files_preview::explain(status),theme::PillErrText);return;}
    if(result->info.kind==format::Kind::Image)panel.image(*m.window,*result);
    else if(result->info.kind==format::Kind::Text){
        if(!result->bytes)panel.message("Empty document");
        else if(panel.text(*result))panel.line(panel.bottom()-40,"Partial text",theme::PillWarnText);
    }
}
#endif
void drawRows(const Manager& m,const FileLayout& l,unsigned progress,bool partial) {
    const auto& d=*api->gdi;const auto& p=m.list;
    const bool light=theme::aurora();
    const unsigned ink=theme::TextPrimary,muted=theme::TextMuted;
    int x=l.list.x, end=x+l.list.w;
    const bool details=l.list.w>=380,showSize=l.list.w>=308;
    int sizeX=details?end-188:showSize?end-104:end,attrX=end-42;
    int fsX=x+112,totalX=end-180,freeX=end-86;
    const bool wideDrives=light && l.list.w>=430;
    if(wideDrives){totalX=end-224;freeX=end-119;}
    if(p.error!=Error::ok) d.caption(x+8,l.list.y+8,l.list.w-16,theme::PillErrText,m.fs.describe(p.error));
    else if(!p.count) d.text(x+8,l.list.y+8,muted,"No items");
    else for(unsigned i=0;i<p.rows && p.top+i<p.count;++i) {
        Rect r=l.row(i); unsigned idx=p.top+i; bool selected=idx==p.cursor;
#ifdef OS_USER_DOCUMENT
        if(partial && idx!=p.cursor && idx!=m.oldRow)continue;
        if(!p.atDrives() && m.selection.active){Path path;selected=p.path.child(p.entries[i].name,path)==Error::ok && m.selection.contains(path);}
        if(theme::decor){
            // Restore an opaque base first. A repeated overlay must not
            // composite a partially covered edge onto an earlier frame.
            const unsigned bg=light?theme::ListBg:i%2?theme::RowOdd:theme::RowEven;
            d.paint(r,bg);
            const unsigned strength=selected?progress:idx==m.oldRow?255-progress:0;
            if(strength)theme::rounded(d.fill,r.x+2,r.y+1,r.w-3,r.h-2,5,gdi_mix(bg,theme::SelectedRowBg,strength));
            if(light && p.atDrives() && i+1<p.rows)d.fill(r.x+6,r.y+r.h-1,r.w-12,1,theme::PanelBg);
            if(idx==p.cursor)d.fill(r.x,r.y+2,3,r.h-4,theme::SelectedRowBar);
        }else
#endif
        if(light){
            if(selected)theme::rounded(d.fill,r.x+2,r.y+1,r.w-2,r.h-2,4,theme::SelectedRowBg);
            if(p.atDrives() && i+1<p.rows)d.fill(r.x+6,r.y+r.h-1,r.w-12,1,theme::PanelBg);
        }else{
            d.paint(r,selected?theme::SelectedRowBg:i%2?theme::RowOdd:theme::RowEven);
            if(selected) d.fill(r.x,r.y,3,r.h,theme::SelectedRowBar);
        }
        int y=r.y+(r.h-GUI_FONT_H)/2, iy=r.y+(r.h-22)/2;
        char n[21];
        if(p.atDrives()) {
            const auto& drive=p.drives[idx]; char name[4]; driveName(drive.letter,name); name[2]=0;
            itemIcon(d,x+7,iy,(p.removableMask&(1u<<(drive.letter-'A')))?FileIcon::UsbDrive:FileIcon::Drive); d.text(x+34,y,ink,name);
            if(drive.error==Error::ok) {
                d.text(fsX,y,ink,drive.space.type);
                if(!details)continue;
                const FileSize capMiB=drive.space.capacity>>20,freeMiB=drive.space.free>>20;
                if(light){
                    decimal(n,capMiB);
                    d.caption(totalX,y,freeX-totalX-5,ink,n);
                    if(wideDrives && strlen(n)<=7)d.text(totalX+int(strlen(n))*GUI_FONT_W,y,ink," MiB");
                    decimal(n,freeMiB);
                    d.caption(freeX,y-2,end-freeX-3,ink,n);
                    if(wideDrives && strlen(n)<=3)d.text(freeX+int(strlen(n))*GUI_FONT_W,y-2,ink," MiB free");
                    // One thin used-space indicator under the free count.
                    // Scale both operands together, including on multi-TiB media.
                    auto cap=drive.space.capacity,free=drive.space.free;
                    if(cap && free<=cap){
                        const int barW=end-freeX-6,barY=y+GUI_FONT_H;
                        auto used=cap-free;
                        while(cap>0xffffffffu){cap>>=1;used>>=1;}
                        const auto px=ScrollBar::scale(uint32_t(used),unsigned(barW),uint32_t(cap));
                        d.fill(freeX,barY,barW,3,theme::BarTrack);
                        if(free<drive.space.capacity)d.fill(freeX,barY,px?int(px):1,3,theme::BarFill);
                    }
                    continue;
                }
                decimal(n,capMiB); d.caption(totalX,y,40,ink,n);
                decimal(n,freeMiB); d.caption(freeX,y,40,ink,n);
                // Inline teal capacity bars matching the design mockup.
                const int barW=38,barY=r.y+(r.h-6)/2;
                if(drive.space.capacity>0 && freeX-totalX>78){
                    const uint32_t cap32=capMiB?uint32_t(capMiB):1u;
                    const uint32_t free32=freeMiB<=cap32?uint32_t(freeMiB):cap32;
                    const uint32_t used32=cap32-free32;
                    unsigned usedPx=ScrollBar::scale(used32,unsigned(barW-2),cap32);
                    if(used32>0 && usedPx<2)usedPx=2;
                    theme::capacityBar(d.fill,totalX+40,barY,barW,6,usedPx);
                    if(end-(freeX+40)>=barW+4){
                        unsigned freePx=ScrollBar::scale(free32,unsigned(barW-2),cap32);
                        if(free32>0 && freePx<2)freePx=2;
                        theme::capacityBar(d.fill,freeX+40,barY,barW,6,freePx);
                    }
                }
            } else d.caption(fsX,y,end-fsX-4,ink,m.fs.describe(drive.error));
        } else {
            const auto& entry=p.entries[i]; itemIcon(d,x+7,iy,p.icons[i],icons::isShortcut(entry));
            d.label(x+34,y,sizeX-x-39,ink,entry.name);
            if(!showSize)continue;
            if(entry.directory) d.text(sizeX,y,muted,"Folder");
            else {decimal(n,entry.size); d.caption(sizeX,y,details?145:100,ink,n);}
            if(details){char flags[5]; attributes(entry,flags); d.text(attrX,y,muted,flags);}
        }
    }
}
#ifdef OS_USER_DOCUMENT
void toolPulse(Manager& m,const FileLayout& l,int old=-1){
    const auto mark=[&](int i,unsigned alpha){
        const auto r=l.tool(i);
        for(int j=0;j<2;++j){
            const auto base=theme::aurora()?unsigned(theme::WindowBody):
                theme::gradientColor(theme::PanelBg,theme::HeaderBg,33+j,36);
            api->gdi->fill(r.x+6,r.y+r.h+1+j,r.w-12,1,gdi_mix(base,theme::SelectedRowBar,alpha));
        }
    };
    if(old>=0 && m.pulse.mark!=old)mark(old,0);
    if(m.pulse.timing.active())mark(m.pulse.mark,m.pulse.opacity(clickTicks(),theme::decor->ease));
}
#endif
void drawGraphic(Manager& m) {
    const auto& d=*api->gdi; const auto& p=m.list; const auto& w=*m.window;
    api->gui->begin(m.window);
    FileLayout l(m); const unsigned ink=theme::TextPrimary,muted=theme::TextMuted;
    const char* actions[]={"Up","Open","View","Edit","Copy","Paste","New folder"};
    const Entry* e=p.selection();
    Path selected;const bool app=e && !e->directory && p.path.child(e->name,selected)==Error::ok && desktop::launchable(selected);
    Path target;const bool associated=e && !e->directory && associations::resolve(e->name,target);
    const bool text=e && !e->directory && (file_open::text(e->name)||(associated&&file_open::same(target.text(),associations::Editor)));
    bool canPaste=m.state->clipboard.drive()!=0;
#ifdef OS_USER_DOCUMENT
    canPaste=!p.atDrives() && !systemPath(p.path) && !recyclePath(p.path) && m.clipboard.canPaste();
#endif
    bool available[]={!p.atDrives(),p.count!=0,associated,text||app,e&&!e->directory,canPaste,!p.atDrives()};
#ifdef OS_USER_DOCUMENT
    if(!p.atDrives()){
        const auto n=selectionCount(m);
        if(n!=1 || (m.selection.active && !m.selection.contains(currentPath(p))))available[1]=available[2]=available[3]=false;
        available[4]=n!=0;
    }
#endif
    const bool light=theme::aurora();
#ifdef OS_USER_DOCUMENT
    m.enabledTools=0;
    for(int i=0;i<7;++i)if(available[i])m.enabledTools|=1u<<i;
#endif
    if(light){
        for(int i=0;i<7;++i){
            const auto b=l.tool(i);
            const char* label=i==3 && app?(b.w<68?"Link":"Link+"):i==6 && b.w<116?"New":actions[i];
            if(theme::decor)theme::buttonBox(d.fill,b.x+1,b.y,b.w-2,b.h,available[i]);
            files_toolbar::command(d,b,i,label,available[i]);
        }
        auto path=l.location;
#ifdef OS_USER_DOCUMENT
        path.w=l.previewButton().x-path.x-4;
#endif
        files_toolbar::panel(d,path,theme::InputBg);
    }else{
        theme::gradientV(d.fill,w.frame.x+1,w.frame.y+28,w.frame.w-2,36,theme::PanelBg,theme::HeaderBg);
        theme::hline(d.fill,w.frame.x+1,w.frame.y+64,w.frame.w-2,theme::HeaderLine);
        for(int i=0;i<7;++i) api->gui->button(l.tool(i),i==3 && app?"Link+":i==6 && l.tool(i).w<110?(l.tool(i).w<73?"New":"Folder+"):actions[i],available[i]);
        d.paint(l.location,theme::InputBg);
        theme::outline(d.fill,l.location.x,l.location.y,l.location.w,l.location.h,theme::BorderSoft);
    }
    d.caption(l.location.x+6,l.location.y+4,48,muted,"Path:");
 #ifdef OS_USER_DOCUMENT
    const auto toggle=l.previewButton();
    d.label(l.location.x+56,l.location.y+4,toggle.x-l.location.x-62,ink,p.atDrives()?"Drives":p.path.text());
    if(light){
        files_toolbar::panel(d,toggle,m.previewEnabled?theme::SelectedNavBg:theme::InputBg);
        d.text(toggle.x+7,toggle.y+4,m.previewEnabled?theme::SelectedText:ink,"Preview [P]");
        files_toolbar::panel(d,l.searchButton(),theme::InputBg);
        files_toolbar::command(d,l.searchButton(),7,"Search [S]",w.managed);
    }else{
        theme::buttonBox(d.fill,toggle.x,toggle.y,toggle.w,toggle.h,true,m.previewEnabled);
        d.text(toggle.x+11,toggle.y+4,ink,"Preview P");
        if(m.previewEnabled)d.fill(toggle.x+3,toggle.y+toggle.h-4,toggle.w-6,2,theme::SelectedRowBar);
        api->gui->button(l.searchButton(),"Search S",w.managed);
    }
 #else
    d.label(l.location.x+56,l.location.y+4,l.location.w-62,ink,p.atDrives()?"Drives":p.path.text());
 #endif
    if(light){
        files_toolbar::panel(d,l.sidebar,theme::PanelBg);
        const auto q=l.nav(0);
        if(p.atDrives())theme::rounded(d.fill,q.x,q.y,q.w,q.h,4,theme::SelectedRowBg);
    }else{
        d.paint(l.sidebar,theme::SidebarBg);
        theme::outline(d.fill,l.sidebar.x,l.sidebar.y,l.sidebar.w,l.sidebar.h,theme::SidebarEdge);
        theme::buttonBox(d.fill,l.nav(0).x,l.nav(0).y,l.nav(0).w,l.nav(0).h,true,p.atDrives());
    }
    d.text(l.sidebar.x+8,l.sidebar.y+9,muted,"Locations");
    d.label(l.nav(0).x+6,l.nav(0).y+(l.nav(0).h-GUI_FONT_H)/2,l.nav(0).w-12,p.atDrives()?theme::TextPrimary:theme::TextMuted,"All drives");
    unsigned pos=1; uint32_t mask=m.fs.mountedMask();
    for(unsigned i=0;i<26 && pos<=4;++i) if(mask&(uint32_t(1)<<i)) {
        char name[4]; driveName(char('A'+i),name); name[2]=0;
        Rect q=l.nav(pos++);
        const bool isCurrent=p.path.drive()==char('A'+i);
        if(light){
            if(isCurrent)theme::rounded(d.fill,q.x,q.y,q.w,q.h,4,theme::SelectedRowBg);
        }else if(isCurrent){
            theme::gradientV(d.fill,q.x,q.y,q.w,q.h,theme::SelectedNavHi,theme::SelectedNavBg);
            theme::outline(d.fill,q.x,q.y,q.w,q.h,theme::SelectedNavBorder);
        }else{
            theme::buttonBox(d.fill,q.x,q.y,q.w,q.h,true,false);
        }
        const unsigned tcol=isCurrent&&!light?theme::SelectedText:theme::TextPrimary;
        const unsigned mcol=isCurrent&&!light?0xdff2f8:muted;
        d.label(q.x+6,q.y+(q.h-GUI_FONT_H)/2,24,tcol,name);
        if(i==2) d.text(q.x+30,q.y+(q.h-GUI_FONT_H)/2,mcol,"System");
        else if(p.removableMask&(1u<<i)) d.text(q.x+30,q.y+(q.h-GUI_FONT_H)/2,mcol,"USB");
    }
    if(light){
        const auto q=l.nav(5);d.text(q.x+6,q.y+(q.h-GUI_FONT_H)/2,ink,"Desktop");
    }else api->gui->button(l.nav(5),"Desktop",1);
    api->gui->button(l.nav(6),"Prev page",p.top!=0);
    api->gui->button(l.nav(7),"Next page",p.top+p.rows<p.count);
    if(light){
        const Rect content={l.header.x,l.header.y,l.header.w+14,l.sidebar.h};
        files_toolbar::panel(d,content,theme::ListBg);
        theme::rounded(d.fill,content.x,content.y,content.w,l.header.h,6,theme::HeaderBg);
        d.fill(content.x,l.list.y-6,content.w,5,theme::HeaderBg);
        d.fill(content.x,l.list.y-1,content.w,1,theme::HeaderLine);
    }else{
        theme::gradientV(d.fill,l.header.x,l.header.y,l.header.w,l.header.h,theme::PanelBg,theme::HeaderBg);
        theme::outline(d.fill,l.header.x,l.header.y,l.header.w,l.header.h,theme::HeaderLine);
        d.paint(l.list,theme::ListBg);
        theme::outline(d.fill,l.list.x,l.list.y,l.list.w,l.list.h,theme::HeaderLine);
    }
    int x=l.list.x, end=x+l.list.w;
    const bool details=l.list.w>=380,showSize=l.list.w>=308;
    int sizeX=details?end-188:showSize?end-104:end,attrX=end-42;
    int fsX=x+112,totalX=end-180,freeX=end-86;
    const bool wideDrives=light && l.list.w>=430;
    if(wideDrives){totalX=end-224;freeX=end-119;}
    d.text(x+7,l.header.y+4,muted,p.atDrives()?"Drive":"Name");
    if(p.atDrives()) {
        d.text(fsX,l.header.y+4,muted,"Type");
        if(details){d.text(totalX,l.header.y+4,muted,"Total MiB"); d.text(freeX,l.header.y+4,muted,"Free MiB");}
    } else if(showSize) {
        d.text(sizeX,l.header.y+4,muted,details?"Size (bytes)":"Bytes");
        if(details)d.text(attrX,l.header.y+4,muted,"Attr");
    }
#ifdef OS_USER_DOCUMENT
    uint32_t stride=0;
    if(m.transition.active() && !documentPixels(w,l.list,stride))m.transition.cancel();
    const bool animate=m.transition.active();
#else
    constexpr bool animate=false;
#endif
    drawRows(m,l,animate?38:255,false);
    char count[21]; decimal(count,p.count); d.text(l.sidebar.x+8,l.sidebar.y+l.sidebar.h-15,muted,count);
    d.text(l.sidebar.x+58,l.sidebar.y+l.sidebar.h-15,muted,p.count==1?"item":"items");
    ScrollBar{}.draw(d,l.scrollTrack(),p.count,p.rows,p.top);
    if(!light){
        d.paint(l.status,theme::PanelBg);
        theme::outline(d.fill,l.status.x,l.status.y,l.status.w,l.status.h,theme::HeaderLine);
    }
#ifdef OS_USER_DOCUMENT
    if(l.pane.w)drawPreview(m,l.pane);
    if(m.previewEnabled && !l.pane.w && !*m.status){
        d.caption(l.status.x+6,l.status.y+4,l.status.w-12,muted,"Widen the window to show Preview");
    }else if(!*m.status && m.selection.active && !p.atDrives()){
        char n[21];decimal(n,selectionCount(m));d.text(l.status.x+6,l.status.y+4,ink,n);
        d.text(l.status.x+6+int(strlen(n)+1)*GUI_FONT_W,l.status.y+4,ink,"selected");
    }else
#endif
    if(*m.status) d.caption(l.status.x+6,l.status.y+4,l.status.w-12,ink,m.status);
    else if(m.state->clipboard.drive()) d.label(l.status.x+6,l.status.y+4,l.status.w-12,ink,m.state->clipboard.text());
    else if(e) d.label(l.status.x+6,l.status.y+4,l.status.w-12,ink,e->name);
    else d.text(l.status.x+6,l.status.y+4,muted,"Double-click an item to open");
#ifdef OS_USER_DOCUMENT
    if(m.pulse.timing.active())toolPulse(m,l);
    if(const auto* menu=contextMenuApi();os::menu::valid(menu) && m.clipboard.popup.depth)menu->draw(&m.clipboard.popup);
#endif
    api->gui->present(m.window);
#ifdef OS_USER_DOCUMENT
    if(animate){
        m.transition.begin(clickTicks(),15);
        serial("UIFX FILES START\r\n");
    }
#endif
}
void draw(Manager& m,unsigned previous=~0u) {
    if(m.window) {
#ifdef OS_USER_DOCUMENT
        m.transition.cancel();
        if(theme::decor && m.window->managed && m.window->cached && !m.selection.active &&
           m.list.error==Error::ok && previous!=m.list.cursor && previous-m.list.top<m.list.rows &&
           previous<m.list.count && m.list.cursor-m.list.top<m.list.rows && m.list.cursor<m.list.count){
            m.oldRow=previous;
            m.transition.begin(clickTicks(),15);
        }
        syncPreview(m); // replace the selection before showing the next frame
#endif
        drawGraphic(m); return;
    }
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
    p.path=dst;p.manualTop=false;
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
#ifdef OS_USER_DOCUMENT
    m.selection.reset();
#endif
    reportLocation(p);
}
void handle(Manager& m,int key,const Pointer* pointer) {
    auto& p=m.list;
    m.status="";
    if(m.window&&p.manualTop){
        if(key==K_POINTER){const int row=pointer->row;if(row>=0&&unsigned(row)<p.rows&&p.top+unsigned(row)<p.count){p.cursor=p.top+unsigned(row);reportSelection(p);return;}}
        else if(key==K_UP||key==K_DOWN||key==K_PAGEUP||key==K_PAGEDOWN||key==K_HOME||key==K_END)p.manualTop=false;
    }
    const unsigned old=p.top;
    if (p.error==Error::ok && (m.window ? (!p.manualTop && ui_navigate(&p,int(p.rows),key,pointer->row)) :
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
#ifdef OS_USER_DOCUMENT
constexpr uint32_t MenuFolder=menu::Custom,MenuRefresh=menu::Custom+1,MenuShortcut=menu::Custom+2,MenuSearch=menu::Custom+4,MenuOpenWith=menu::Custom+5;
void graphicalDelete(Manager& m,const Path& path,bool permanent){
    if(!selectionCount(m)){m.status="Select files or folders";return;}
    TuiDialog prompt{permanent?"Permanent deletion":"Move to Recycle bin",permanent?"Permanently delete selected items?":"Move selected items to Recycle bin?",nullptr,permanent?"Delete":"Move",nullptr,0,0};
    drawPrompt(m,prompt);serial("DELETE CONFIRM\r\n");
    if(readPrompt(m,prompt)!=TUI_ACCEPT){m.status="Cancelled";return;}
    const auto rc=m.clipboard.remove(m.selection,path,permanent);
    m.status=rc==user::Ok?"Delete operation queued":FileClipboardUi::error(rc);
    if(rc==user::Ok){serial("DELETE QUEUED\r\n");m.selection.reset();}
}
void graphicalRename(Manager& m,const Path& path){
    if(!path.drive() || selectionCount(m)!=1){m.status="Select one item";return;}
    char name[NameCapacity]{};memcpy(name,path.name(),strlen(path.name())+1);
    TuiEdit edit{name,sizeof name,unsigned(strlen(name)),1};
    TuiDialog prompt{"Rename","New name",path.text(),"Rename",&edit,0,1};
    drawPrompt(m,prompt);serial("RENAME INPUT\r\n");
    if(readPrompt(m,prompt)!=TUI_ACCEPT){m.status="Cancelled";return;}
    const auto rc=m.clipboard.rename(path,name);m.status=rc==user::Ok?"Rename queued":FileClipboardUi::error(rc);
    if(rc==user::Ok){serial("RENAME QUEUED\r\n");m.selection.reset();}
}
void refreshClipboard(Manager& m){
    m.clipboard.refresh(false,false,!m.list.atDrives() && m.list.error==Error::ok && !systemPath(m.list.path));
}
void graphicalCopy(Manager& m,uint32_t command,const Path& path){
    const auto rc=m.selection.active?m.clipboard.select(m.fs,m.selection,command):m.clipboard.select(m.fs,path,command);
    m.status=rc==user::Ok?(command==menu::Cut?"Cut to clipboard":"Copied to clipboard"):FileClipboardUi::error(rc);
    if(rc==user::Ok){
        if(selectionCount(m)==1){Path single=path;if(m.selection.active)Path::parse(m.selection.at(0),single);m.state->clipboard=single;line(command==menu::Cut?"CUT CLIPBOARD":"CLIPBOARD",single.text());}
        else {m.state->clipboard={};char n[21];decimal(n,selectionCount(m));line(command==menu::Cut?"CUT GROUP":"COPY GROUP",n);}
    }
    else line("CLIPBOARD ERROR",m.status);
    refreshClipboard(m);
}
void graphicalPaste(Manager& m,bool keepBoth=false){
    const auto rc=m.clipboard.paste(m.list.path,keepBoth);
    m.status=rc==user::Ok?"File transfer queued":FileClipboardUi::error(rc);
    line(rc==user::Ok?"FILES PASTE QUEUED":"FILES PASTE BLOCKED",m.status);
}
void pollClipboard(Manager& m){
    if(const auto* status=m.clipboard.poll()){
        m.status=status;if(!m.clipboard.busy()){refresh(m);restore(m,m.clipboard.completedTarget);refreshClipboard(m);}
    }
}
// A small temporary document window for the retained desktop. Commands use
// exactly the same clipboard and asynchronous file service as Files itself.
Action desktopSearch(const Services* api,Session& session);
Action desktopMenu(const Services* api,Session& session){
    GuiWindow w{};
    const auto* widgets=contextMenuApi();
    FileClipboardUi clipboard;Entry e{};const auto& path=session.browser.selected;
    FileSelection selected;
    const auto& snapshot=session.desktop;
    if(snapshot.command==K_START)return desktopSearch(api,session);
    if(session.desktop.command==K_DROP){
        const auto rc=clipboard.drop(session.browser.directory);
        serial(rc==user::Ok?"DESKTOP DROP QUEUED\r\n":"DESKTOP DROP FAILED\r\n");
        if(rc!=user::Ok)line("DROP ERROR",FileClipboardUi::error(rc));
        return Action::Shell;
    }
    auto current=[&](){user::FileWatchResult r{};return user::fileWatch(snapshot.revision,1u<<2,r,0)==user::Ok && !r.changed;};
    const bool valid=snapshot.command!=K_PASTE && current() && selected.collectMask(api->fs,session.browser.directory,snapshot.top,
        desktop::pageSize(desktop::Layout(session.mode)),snapshot.mask,snapshot.all!=0) && current();
    const bool hit=valid && selected.count();
    clipboard.refresh(hit,hit && (selected.count()>1 || (path.drive() && api->fs.stat(path,e)==Error::ok && FileClipboardUi::canCut(path,e))),true);
    auto execute=[&](uint32_t command){
        if(clipboard.historyCommand(command))return clipboard.clipboardHistory(command);
        if(command==FileClipboardUi::UndoCommand || command==FileClipboardUi::RedoCommand)return clipboard.history(command==FileClipboardUi::RedoCommand);
        if(command==FileClipboardUi::BinCommand)return openRecycleBin();
        if(command==FileClipboardUi::TransfersCommand)return openTransferManager();
        if(command==MenuSearch)return search::open(Path{});
        if(command==menu::Paste || command==FileClipboardUi::KeepBothCommand)return clipboard.paste(session.browser.directory,command==FileClipboardUi::KeepBothCommand);
        if(!valid || !current())return uint32_t(user::Busy);
        if(command==FileClipboardUi::CopyPathCommand){if(selected.count()!=1)return uint32_t(user::BadArgument);Path item;if(Path::parse(selected.at(0),item)!=Error::ok)return uint32_t(user::BadArgument);return clipboard.copyPath(item);}
        if(command==menu::Properties){if(selected.count()!=1)return uint32_t(user::BadArgument);Path item;if(Path::parse(selected.at(0),item)!=Error::ok)return uint32_t(user::BadArgument);return user::showFileProperties(item);}
        if(command==menu::Delete || command==FileClipboardUi::EraseCommand){
            const bool permanent=command==FileClipboardUi::EraseCommand;
            TuiDialog prompt{permanent?"Permanent deletion":"Move to Recycle bin",permanent?"Permanently delete selected items?":"Move selected items to Recycle bin?",nullptr,permanent?"Delete":"Move",nullptr,0,0};
            api->gui->dialog(&w,&prompt);serial("DELETE CONFIRM\r\n");
            if(api->gui->readDialog(&w,&prompt)!=TUI_ACCEPT)return uint32_t(user::Interrupted);
            return clipboard.remove(selected,path,permanent);
        }
        if(command==FileClipboardUi::RenameCommand){
            if(selected.count()!=1)return uint32_t(user::BadArgument);
            Path item;if(Path::parse(selected.at(0),item)!=Error::ok)return uint32_t(user::BadArgument);
            char name[NameCapacity]{};memcpy(name,item.name(),strlen(item.name())+1);
            TuiEdit edit{name,sizeof name,unsigned(strlen(name)),1};TuiDialog prompt{"Rename","New name",item.text(),"Rename",&edit,0,1};
            api->gui->dialog(&w,&prompt);serial("RENAME INPUT\r\n");
            if(api->gui->readDialog(&w,&prompt)!=TUI_ACCEPT)return uint32_t(user::Interrupted);
            return clipboard.rename(item,name);
        }
        return clipboard.select(api->fs,selected,command);
    };
    auto report=[&](uint32_t command,uint32_t rc){
        if(command==menu::Properties||command==MenuSearch||clipboard.historyCommand(command)||command==FileClipboardUi::CopyPathCommand)return;
        if(rc==user::Ok)serial(command==menu::Paste || command==FileClipboardUi::KeepBothCommand?"DESKTOP PASTE QUEUED\r\n":command==menu::Cut?"DESKTOP CUT\r\n":"DESKTOP COPY\r\n");
        else serial("DESKTOP CLIPBOARD ERROR\r\n");
    };
    const char* error=nullptr;
    const bool needsPrompt=snapshot.command==K_DELETE || snapshot.command==K_DELETE_PERMANENT || snapshot.command==K_F2;
    if(snapshot.command && !needsPrompt){
        const auto command=snapshot.command==K_COPY?menu::Copy:snapshot.command==K_CUT?menu::Cut:snapshot.command==K_PASTE?menu::Paste:snapshot.command==K_UNDO?FileClipboardUi::UndoCommand:snapshot.command==K_REDO?FileClipboardUi::RedoCommand:FileClipboardUi::BinCommand;
        const auto rc=execute(command);report(command,rc);
        if(rc==user::Ok)return Action::Shell;
        error=(command==FileClipboardUi::UndoCommand || command==FileClipboardUi::RedoCommand)?FileClipboardUi::historyMessage(rc,command==FileClipboardUi::RedoCommand):FileClipboardUi::error(rc);
    }
    if(!api->gui || !menu::valid(widgets) || !api->gui->open(&w,&session.filesWindow,session.mode,session.prefs.accent,"Desktop menu",280,210))return Action::Rejected;
    if(needsPrompt){
        const auto command=snapshot.command==K_F2?FileClipboardUi::RenameCommand:snapshot.command==K_DELETE_PERMANENT?FileClipboardUi::EraseCommand:menu::Delete;
        const auto rc=execute(command);if(rc==user::Ok || rc==user::Interrupted)return Action::Shell;
        error=FileClipboardUi::error(rc);
    }
    const auto& c=clipboard.items();auto copy=c.copy,cut=c.cut,paste=c.paste;
    if(!clipboard.canPaste())paste.flags|=menu::Disabled;
    constexpr uint32_t CancelMenu=menu::Custom+3;
    menu::Item items[menu::MaxItems]{};unsigned n=0;
    if(hit){items[n++]=copy;items[n++]=cut;}
    items[n++]=paste;items[n++]=clipboard.keepBothItem();clipboard.appendHistory(items,menu::MaxItems,n,12);if(hit)items[n++]=clipboard.copyPathItem(selected.count()==1);items[n++]=clipboard.transfersItem();items[n++]=clipboard.binItem();if(hit){items[n++]=menu::standard(menu::Delete);items[n++]=clipboard.eraseItem(true);items[n++]=clipboard.renameItem(selected.count()==1);items[n++]=menu::standard(menu::Properties,selected.count()==1);}if(!hit)items[n++]={MenuSearch,menu::Root,0,menu::NoIcon,"Search files",nullptr};items[n++]=clipboard.historyItem(false);items[n++]=clipboard.historyItem(true);items[n++]=menu::separator();items[n++]={CancelMenu,menu::Root,0,menu::NoIcon,"Cancel",nullptr};
    auto bounds=[&](){const auto f=w.frame;return GdiRect{f.x+1,f.y+28,f.w-2,f.h-29};};
    auto b=bounds();if(!widgets->open(&clipboard.popup,b,b.x+4,b.y+4,items,n))return Action::Rejected;
    auto paint=[&](){api->gui->begin(&w);if(error){const auto r=bounds();api->gdi->label(r.x+8,r.y+12,r.w-16,0x253b50,error);api->gdi->label(r.x+8,r.y+40,r.w-16,0x546a7d,"Esc to close");}else widgets->draw(&clipboard.popup);api->gui->present(&w);};
    paint();serial("DESKTOP CONTEXT MENU OPEN\r\n");
    for(;;){
        Pointer p{};const int k=api->event(&p);
        if(k==K_ESC || k==K_WINDOW_REFRESH)return Action::Shell;
        if(!error){
            const auto evt=menu::documentEvent(k,&p);const auto result=widgets->step(&clipboard.popup,&evt);
            if(result.flags&menu::Chosen){
                if(result.command==CancelMenu)return Action::Shell;
                const auto rc=execute(result.command);report(result.command,rc);
                if(rc==user::Ok || rc==user::Interrupted)return Action::Shell;
                error=FileClipboardUi::error(rc);paint();continue;
            }
            if(result.flags&menu::Dismissed)return Action::Shell;
            if(result.flags&menu::Consumed){if(result.flags&menu::Redraw)paint();continue;}
        }
        const auto op=api->gui->input(&w,k,&p);
        if(op==GUI_CLOSE || op==GUI_MOVED || op==GUI_RESIZED || op==GUI_MAXIMIZED || op==GUI_RESTORED)return Action::Shell;
    }
}
Action desktopProperties(const Services* api,Session& session){
    GuiWindow w{};if(!api->gui||!api->gui->open(&w,&session.filesWindow,session.mode,session.prefs.accent,"Properties host",280,210))return Action::Shell;
    api->gui->begin(&w);const auto f=w.frame;api->gdi->label(f.x+12,f.y+42,f.w-24,0x253b50,"Opening file properties...");api->gui->present(&w);
    const auto rc=user::showFileProperties(session.browser.selected);
    if(rc!=user::Ok){TuiDialog prompt{"Properties",FileClipboardUi::error(rc),nullptr,"OK",nullptr,0,0};api->gui->dialog(&w,&prompt);api->gui->readDialog(&w,&prompt);}
    return Action::Shell;
}
Action desktopSearch(const Services* api,Session& session){
    const bool launcher=session.desktop.command==K_START||(session.notice&&!strcmp(session.notice,registry::StartNotice));const char* title=launcher?"Applications":"Search";
    GuiWindow w{};if(!api->gui||!api->gui->open(&w,&session.filesWindow,session.mode,session.prefs.accent,title,280,210))return Action::Shell;
    api->gui->begin(&w);auto f=w.frame;api->gdi->label(f.x+12,f.y+42,f.w-24,0x253b50,launcher?"Opening applications...":"Opening file search...");api->gui->present(&w);
    const auto rc=launcher?user::invoke(user::Call::DocStartMenu):search::open(Path{});
    if(rc!=user::Ok){TuiDialog prompt{title,user::apiError(rc),nullptr,"OK",nullptr,0,0};api->gui->dialog(&w,&prompt);api->gui->readDialog(&w,&prompt);}
    return Action::Shell;
}
bool openMenu(Manager& m,const Pointer& pointer){
    const auto* widgets=contextMenuApi();if(!menu::valid(widgets))return false;
    auto& p=m.list;const FileLayout l(m);
    if(!l.list.contains(pointer.x,pointer.y))return false;
    const unsigned row=unsigned((pointer.y-l.list.y)/l.rowHeight);
    const bool hit=p.error==Error::ok && row<p.rows && p.top+row<p.count;
    if(hit){p.cursor=p.top+row;reportSelection(p);}
    const auto* e=hit?p.selection():nullptr;
    Path path;const bool item=e && p.path.child(e->name,path)==Error::ok;
    if(item && (!m.selection.active || !m.selection.contains(path)))m.selection.reset();
    if(!hit)m.selection.reset(true);
    const bool single=selectionCount(m)==1;
    m.clipboard.target=item?path:Path{};
    if(hit && p.atDrives()){char name[4];driveName(p.drives[p.cursor].letter,name);Path::parse(name,m.clipboard.target);}
    const bool writableFolder=!p.atDrives() && p.error==Error::ok && !systemPath(p.path) && !recyclePath(p.path);
    m.clipboard.refresh(item,item && (!single || FileClipboardUi::canCut(path,*e)),writableFolder);
    const auto& c=m.clipboard.items();
    auto copy=c.copy,cut=c.cut,paste=c.paste;
    if(!m.clipboard.canPaste())paste.flags|=menu::Disabled;
    menu::Item items[menu::MaxItems]{};unsigned n=0;
    if(hit){items[n++]=menu::standard(menu::Open,p.atDrives() || single);items[n++]=menu::separator();
        if(!p.atDrives()){items[n++]=copy;items[n++]=cut;}}
    items[n++]=paste;items[n++]=m.clipboard.keepBothItem();
    m.clipboard.appendHistory(items,menu::MaxItems,n,16);
    if(item){items[n++]=menu::separator();
        items[n++]=m.clipboard.copyPathItem(single);
        if(single&&!e->directory&&!file_open::executable(path.name())&&!file_open::extension(path.name(),".LNK")&&!file_open::extension(path.name(),".LIB")&&!file_open::extension(path.name(),".DRV"))items[n++]={MenuOpenWith,menu::Root,0,menu::OpenIcon,"Open with...",nullptr};
        if(single && desktop::launchable(path))items[n++]={MenuShortcut,menu::Root,0,menu::NoIcon,"Create desktop shortcut",nullptr};
        const bool can= !systemPath(path) && !recyclePath(path) && !desktop::same(path.text(),desktop::Folder) && !e->readOnly && !e->hidden && !e->system;
        auto del=menu::standard(menu::Delete,can);del.label="Move to Recycle bin";items[n++]=del;items[n++]=m.clipboard.eraseItem(can);items[n++]=m.clipboard.renameItem(can && single);
        items[n++]=menu::standard(menu::Properties,single);}
    if(hit && p.atDrives())items[n++]=menu::standard(menu::Properties);
    items[n++]=menu::separator();items[n++]={MenuFolder,menu::Root,writableFolder?0u:uint32_t(menu::Disabled),menu::OpenIcon,"New folder",nullptr};
    items[n++]={MenuRefresh,menu::Root,0,menu::NoIcon,"Refresh",nullptr};items[n++]=m.clipboard.transfersItem();items[n++]=m.clipboard.binItem();items[n++]=m.clipboard.historyItem(false);items[n++]=m.clipboard.historyItem(true);
    const auto f=m.window->frame;
    if(!widgets->open(&m.clipboard.popup,{f.x+1,f.y+28,f.w-2,f.h-29},pointer.x,pointer.y,items,n))return false;
    serial("FILES CONTEXT MENU OPEN\r\n");draw(m);return true;
}
#endif
}

#ifdef OS_USER_DOCUMENT
#include "document_api.hpp"
#include "file_dialog_api.hpp"
static __declspec(noinline) os::app::Action managerMain(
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
#ifdef OS_USER_DOCUMENT
        if(native.managed)drag::acceptFiles();
#endif
        m.list.rows=FileLayout(m).rows;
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
#ifdef OS_USER_DOCUMENT
    if(m.window)refreshClipboard(m);
#endif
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
    if(m.window && session.notice && !strcmp(session.notice,TransferNotice)){session.notice=nullptr;const auto rc=openTransferManager();m.status=rc==user::Ok?"File transfers (see taskbar)":user::apiError(rc);draw(m);}
    if(m.window && session.notice && !strcmp(session.notice,recycle::Notice)){session.notice=nullptr;openRecycleBin();draw(m);}
    if(session.openAssociated){
        session.openAssociated=false;Path target;
        if(native.managed && file_open::installed(state.selected)==module::Id::Search){const auto rc=search::open(Path{});if(rc==user::Ok)return Action::Shell;m.status=user::apiError(rc);draw(m);}
        const bool executable=file_open::portable(state.selected);
        if(executable)target=state.selected;
        if(native.managed && (executable||associations::resolve(state.selected.name(),target)||chooseUnknown(state.selected,target))){
            const auto rc=executePath(target,executable?Path{}:state.selected);
            if(rc==user::Ok)return Action::Shell;
            m.status=user::apiError(rc);draw(m);
        } else if(native.managed)return Action::Shell;
    }
#endif
    uint32_t mounted=m.fs.mountedMask();bool moving=false;
    DoubleClick clicks;ScrollBar scrollbar;
    for (;;) {
#ifdef OS_USER_DOCUMENT
        if(m.window){
            // Only the event loop submits work. DocInput blocks between
            // wakeups and keeps the normal pointer / keyboard queue intact.
            if(m.previewEnabled && m.preview.tick()){
                draw(m);
                if(!m.preview.pending())line("FILES PREVIEW",m.preview.result() && m.preview.status()==format::Status::Ok?
                    m.preview.result()->info.label:files_preview::explain(m.preview.status()));
            }
            const unsigned timer=m.transition.active() || m.pulse.timing.active()?2:m.preview.pending()?1:0;
            if(m.timer!=timer){
                if(user::invoke(user::Call::DocRefreshTimer,timer)==user::Ok)m.timer=timer;
                else {
                    if(timer!=2){m.previewEnabled=false;m.status="Preview timer unavailable";}
                    m.pulse={};user::invoke(user::Call::DocRefreshTimer,0);m.timer=0;draw(m);
                }
            }
        }
#endif
        Pointer pointer{};
        int k=m.window ? api->event(&pointer) : session.mode.width ? api->conio->event(&pointer) : get_key();
#ifdef OS_USER_DOCUMENT
        // Resolve pending decoration before a new action can open a modal
        // loop or transfer focus. Pointer motion does not restart the timer.
        const bool interrupt=m.timer==2 && k!=K_TASK_REFRESH && k!=K_UP && k!=K_DOWN &&
                             k!=K_HOME && k!=K_END && (k!=K_POINTER || pointer.pressed);
        if(interrupt){user::invoke(user::Call::DocRefreshTimer,0);m.timer=0;}
        if(m.window && (k==K_TASK_REFRESH || interrupt)){
            if(m.transition.active() || m.pulse.timing.active()){
                if(interrupt){
                    const auto now=clickTicks();m.transition.finishAt(now);m.pulse.timing.finishAt(now);
                }
                const bool rows=m.transition.active();
                const FileLayout layout(m);
                api->gui->overlay(m.window);
                uint32_t stride=0;
                if(documentPixels(native,layout.list,stride)){
                    if(rows){
                        const unsigned alpha=m.transition.sample(clickTicks(),theme::decor->ease);
                        drawRows(m,layout,38+217*alpha/255,true);
                    }
                    toolPulse(m,layout);
                    api->gui->present(m.window);
                    if(rows)serial(m.transition.active()?"UIFX FILES FRAME\r\n":"UIFX FILES END\r\n");
                }else {m.pulse={};draw(m);}
            }
            if(k==K_TASK_REFRESH)continue; // timers are not user clicks
        }
#endif
        const auto mask=m.fs.mountedMask();
        if(mask!=mounted){
            mounted=mask;
            if(p.atDrives()||!(mask&(1u<<(p.path.drive()-'A')))){
                if(!p.atDrives()){p.path=Path{};p.cursor=p.top=0;m.status="Drive removed";}
#ifdef OS_USER_DOCUMENT
                if(m.window)m.selection.reset();
#endif
                refresh(m);draw(m);reportLocation(p);clicks.reset();
            }
        }
        if(k==K_POINTER)clicks.observe(pointer);
        else clicks.reset();
        if (m.window) {
            bool menuCommand=false;
#ifdef OS_USER_DOCUMENT
            if(k==K_DROP){
                clicks.reset();m.clipboard.popup={};Path target=p.path;const FileLayout l(m);
                if(l.pane.contains(pointer.x,pointer.y))target={}; // consume drop without an implicit copy
                if(l.list.contains(pointer.x,pointer.y)){
                    const unsigned row=unsigned((pointer.y-l.list.y)/l.rowHeight);
                    if(row<p.rows && p.top+row<p.count && p.error==Error::ok){
                        if(p.atDrives()){char name[4];driveName(p.drives[p.top+row].letter,name);Path::parse(name,target);}
                        else if(p.entries[row].directory)p.path.child(p.entries[row].name,target);
                    }
                }
                if(l.nav(5).contains(pointer.x,pointer.y))Path::parse(desktop::Folder,target);
                else{unsigned pos=1;uint32_t mask=m.fs.mountedMask();for(unsigned i=0;i<26 && pos<=5;++i)if(mask&(uint32_t(1)<<i)){
                    if(l.nav(pos++).contains(pointer.x,pointer.y)){char name[4];driveName(char('A'+i),name);Path::parse(name,target);break;}
                }}
                const auto rc=m.clipboard.drop(target);m.status=rc==user::Ok?"File drop queued":FileClipboardUi::error(rc);
                serial(rc==user::Ok?"FILES DROP QUEUED\r\n":"FILES DROP FAILED\r\n");
                if(rc!=user::Ok)line("DROP ERROR",m.status);draw(m);continue;
            }
#endif
#ifdef OS_USER_DOCUMENT
            if(const auto* widgets=contextMenuApi();menu::valid(widgets)){
                const auto e=menu::documentEvent(k,&pointer);
                const auto result=widgets->step(&m.clipboard.popup,&e);
                if(result.flags&menu::Chosen){
                    clicks.reset();draw(m); // remove popup before launching dialogs or applications
                    if(m.clipboard.historyCommand(result.command)){const auto rc=m.clipboard.clipboardHistory(result.command);m.status=FileClipboardUi::clipboardHistoryMessage(result.command,rc);refreshClipboard(m);draw(m);continue;}
                    switch(result.command){
                    case menu::Copy:case menu::Cut:graphicalCopy(m,result.command,m.clipboard.target);draw(m);continue;
                    case menu::Paste:graphicalPaste(m);draw(m);continue;
                    case FileClipboardUi::KeepBothCommand:graphicalPaste(m,true);draw(m);continue;
                    case FileClipboardUi::CopyPathCommand:{const auto rc=m.clipboard.copyPath(m.clipboard.target);m.status=rc==user::Ok?"Path copied":FileClipboardUi::error(rc);refreshClipboard(m);draw(m);continue;}
                    case MenuOpenWith:{Path target;if(chooseUnknown(m.clipboard.target,target)){const auto rc=executePath(target,m.clipboard.target);m.status=rc==user::Ok?"Opened":user::apiError(rc);}draw(m);continue;}
                    case FileClipboardUi::TransfersCommand:openTransferManager();draw(m);continue;
                    case MenuRefresh:refresh(m);refreshClipboard(m);draw(m);continue;
                    case MenuShortcut:k='l';break;
                    case MenuFolder:k=K_F7;break;
                    case menu::Open:k=K_ENTER;break;
                    case menu::Delete:graphicalDelete(m,m.clipboard.target,false);draw(m);continue;
                    case FileClipboardUi::EraseCommand:graphicalDelete(m,m.clipboard.target,true);draw(m);continue;
                    case FileClipboardUi::RenameCommand:graphicalRename(m,m.clipboard.target);draw(m);continue;
                    case FileClipboardUi::BinCommand:openRecycleBin();draw(m);continue;
                    case FileClipboardUi::UndoCommand:case FileClipboardUi::RedoCommand:{const bool redo=result.command==FileClipboardUi::RedoCommand;m.status=FileClipboardUi::historyMessage(m.clipboard.history(redo),redo);draw(m);continue;}
                    case menu::Properties:{bool changed=false;const auto rc=user::showFileProperties(m.clipboard.target,&changed);m.status=rc==user::Ok?(changed?"Shortcut target saved":""):FileClipboardUi::error(rc);if(changed)refresh(m);draw(m);continue;}
                    default:continue;
                    }
                    // Pending click belonged to the menu, not the window frame.
                    // GUI geometry processing below must not see that click.
                    pointer={};menuCommand=true;
                }else if(result.flags&menu::Consumed){
                    if(result.flags&menu::Redraw)draw(m);continue;
                }else if(result.flags&menu::Redraw)draw(m);
                if(k==K_POINTER && (pointer.pressed&2) && !native.capture){clicks.reset();if(openMenu(m,pointer))continue;}
            }
            if(!menuCommand && !m.clipboard.popup.depth && (k!=K_POINTER || pointer.pressed))pollClipboard(m);
#endif
            if(k==K_F1 && native.managed) {
                if(!api->tasks->startBackground(module::Id::Window)) {
                    m.status="Cannot open Ring 3 window"; draw(m);
                }
                continue;
            }
            if(k==K_WINDOW_REFRESH) {
#ifdef OS_USER_DOCUMENT
                if(m.previewEnabled)m.preview.tick();
                refreshClipboard(m);
#endif
                refresh(m); draw(m); serial("WINDOW Files\r\n"); serial("READY\r\n"); continue;
            }
            if (!native.capture) moving=false;
            if(!native.capture&&!menuCommand){
                FileLayout l(m);unsigned offset=p.top;
                if((k==K_SCROLL_UP || k==K_SCROLL_DOWN) && l.pane.contains(pointer.x,pointer.y))continue;
                if(scrollbar.input(k,pointer,l.scrollTrack(),p.count,p.rows,offset)){
                    if(offset!=p.top){p.manualTop=true;p.top=offset;
                        if(p.cursor<p.top||p.cursor>=p.top+p.rows)p.cursor=p.top;
                        if(!p.atDrives())refresh(m);
                    }
                    clicks.reset();draw(m);continue;
                }
            }
            int op=menuCommand?GUI_PASS:api->gui->input(&native,k,&pointer);
#ifdef OS_USER_DOCUMENT
            if(theme::decor && native.cached && native.managed && !native.capture &&
               k==K_POINTER && !m.clipboard.popup.depth && (op==GUI_PASS || op==GUI_HANDLED)){
                FileLayout l(m);
                int hit=-1;
                for(int i=0;i<7;++i)if((m.enabledTools&(1u<<i)) && l.tool(i).contains(pointer.x,pointer.y))hit=i;
                const int old=m.pulse.timing.active()?m.pulse.mark:-1;
                if((hit!=m.pulse.hover || pointer.pressed&1) && m.pulse.point(hit,pointer.pressed&1,clickTicks())){
                    api->gui->overlay(m.window);uint32_t stride=0;
                    if(documentPixels(native,l.toolbar,stride)){
                        toolPulse(m,l,old);
                        api->gui->present(m.window);
                    }else {m.pulse={};draw(m);}
                }
            }
#endif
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
                p.rows=FileLayout(m).rows;
                choosePage(p);
                if (previous!=p.top && !p.atDrives()) refresh(m);
                draw(m);
                if (op==GUI_MAXIMIZED) serial("FILES GUI MAXIMIZED\r\n");
                else if (op==GUI_RESTORED) serial("FILES GUI RESTORED\r\n");
                else if (!moving) serial("FILES GUI RESIZED\r\n");
                moving=true;
                continue;
            }
#ifdef OS_USER_DOCUMENT
            if(k=='p' || k=='P' || (k==K_POINTER && (pointer.pressed&1) &&
                   FileLayout(m).previewButton().contains(pointer.x,pointer.y))){
                clicks.reset();scrollbar.dragging=false;
                m.previewEnabled=!m.previewEnabled;m.status="";
                draw(m);serial(m.previewEnabled?"FILES PREVIEW ON\r\n":"FILES PREVIEW OFF\r\n");
                continue;
            }
#endif
            if (k==K_POINTER) {
                if(!(pointer.pressed&1))continue;
                FileLayout l(m); int x=pointer.x,y=pointer.y;
                if(!l.list.contains(x,y))clicks.reset();
#ifdef OS_USER_DOCUMENT
                if(l.searchButton().contains(x,y)&&native.managed){const auto rc=search::open(p.path);m.status=rc==user::Ok?"":user::apiError(rc);draw(m);continue;}
#endif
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
#ifdef OS_USER_DOCUMENT
        if(m.window && !p.atDrives() && p.error==Error::ok){
            if(k==K_SELECT_ALL){
                clicks.reset();m.status=m.selection.collect(m.fs,p.path)?"":"Cannot select all (memory or item limit)";
                reportGroup(m);draw(m);continue;
            }
            if(k==K_POINTER){
                const int row=pointer.row;
                if(row>=0 && unsigned(row)<p.rows && p.top+unsigned(row)<p.count){
                    const Path previous=currentPath(p);Path target;
                    if(p.path.child(p.entries[row].name,target)==Error::ok){
                        if(native.managed)drag::beginFiles(m.selection,target,pointer);
                        if(!(pointer.buttons&(PointerCtrl|PointerShift)) && m.selection.active && m.selection.count()>1 && m.selection.contains(target)){
                            p.cursor=p.top+unsigned(row);draw(m);continue;
                        }
                    }
                    if(p.path.child(p.entries[row].name,target)==Error::ok && (pointer.buttons&(PointerCtrl|PointerShift))){
                        clicks.reset();
                        const bool ok=(pointer.buttons&PointerShift)?m.selection.range(m.fs,p.path,target,previous):m.selection.toggle(target,previous);
                        if(ok)p.cursor=p.top+unsigned(row);
                        m.status=ok?"":"Cannot extend selection";
                        reportGroup(m);draw(m);continue;
                    }
                    m.selection.reset(); // plain click or double click
                }else {m.selection.reset(true);m.status="";reportGroup(m);draw(m);continue;}
            }
            int move=0;
            switch(k){case K_SELECT_UP:case K_SELECT_LEFT:move=K_UP;break;
                case K_SELECT_DOWN:case K_SELECT_RIGHT:move=K_DOWN;break;
                case K_SELECT_HOME:move=K_HOME;break;case K_SELECT_END:move=K_END;break;}
            if(move){
                const Path previous=currentPath(p);
                const unsigned top=p.top,cursor=p.cursor;
                p.manualTop=false;ui_navigate(&p,int(p.rows),move,-1);if(p.top!=top)refresh(m);
                const Path target=currentPath(p);
                if(!target.drive() || !m.selection.range(m.fs,p.path,target,previous)){
                    p.cursor=cursor;p.top=top;refresh(m);m.status="Cannot extend selection";
                }else m.status="";
                reportGroup(m);draw(m);continue;
            }
            if(k==K_UP || k==K_DOWN || k==K_LEFT || k==K_RIGHT || k==K_HOME || k==K_END || k==K_TAB)m.selection.reset();
            // Do not silently apply a single-item action to one member of a group.
            if((k==K_ENTER || k==K_F2 || k==K_F3 || k==K_F4 || k=='l' || k=='L') &&
               m.selection.active && (selectionCount(m)!=1 || !m.selection.contains(currentPath(p)))){
                m.status="Select one item for this action";draw(m);continue;
            }
        }
        if(m.window && (k==K_DELETE || k==K_DELETE_PERMANENT)){graphicalDelete(m,currentPath(p),k==K_DELETE_PERMANENT);draw(m);continue;}
        if(m.window && k==K_F2){graphicalRename(m,currentPath(p));draw(m);continue;}
        if(m.window && (k==K_UNDO || k==K_REDO)){const bool redo=k==K_REDO;m.status=FileClipboardUi::historyMessage(m.clipboard.history(redo),redo);draw(m);continue;}
        if(m.window && (k=='b' || k=='B')){openRecycleBin();draw(m);continue;}
        if(m.window && native.managed && (k=='s' || k=='S')){const auto rc=search::open(p.path);m.status=rc==user::Ok?"":user::apiError(rc);draw(m);continue;}
        if(m.window && (k=='t' || k=='T')){const auto rc=openTransferManager();m.status=rc==user::Ok?"File transfers (see taskbar)":user::apiError(rc);draw(m);continue;}
        if(m.window && (k==K_F5 || k==K_F6 || k==K_COPY || k==K_CUT || k==K_PASTE)){
            pollClipboard(m);
            if(k==K_F5 || k==K_COPY || k==K_CUT){
                const auto selected=currentPath(p);
                if(selectionCount(m) && (selected.drive() || m.selection.active))graphicalCopy(m,k==K_CUT?menu::Cut:menu::Copy,selected);else m.status="Select files or folders";
            }
            else {refreshClipboard(m);graphicalPaste(m);}
            draw(m);continue;
        }
#endif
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
                    Path target;auto rc=desktop::readTarget(m.fs,path,target);
                    if(rc==Error::ok){
                        Entry linked{};rc=m.fs.stat(target,linked);
                        if(rc==Error::ok && linked.directory){openPath(m,target);draw(m);continue;}
                        if(rc==Error::ok && !desktop::launchable(target)){
                            if(desktop::shortcut(target.name()) || file_open::executable(target.name()))rc=Error::denied;
#ifdef OS_USER_DOCUMENT
                            else if(native.managed){
                                Path application;
                                if(associations::resolve(target.name(),application) || chooseUnknown(target,application)){
                                    const auto result=executePath(application,target);
                                    if(result!=user::Ok)m.status=user::apiError(result);
                                    else line("SHORTCUT OPEN",target.text());
                                }
                                draw(m);continue;
                            }
#endif
                            else rc=Error::denied;
                        }
                    }
                    if(rc==Error::ok)rc=desktop::resolveApplication(m.fs,path,target,id);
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
        const auto previous=p.cursor,oldTop=p.top;
        handle(m,k,&pointer);
        const bool navigate=k==K_POINTER || k==K_UP || k==K_DOWN || k==K_HOME || k==K_END;
        draw(m,navigate && p.top==oldTop?previous:~0u);
    }
}
#ifdef OS_USER_DOCUMENT
static os::app::Action documentMain(const os::app::Services* services,os::app::Session& session){
    if(!os::app::accepts(services) || !services->fs.mountedMask)return os::app::Action::Rejected;
    api=services;
    // Do not reserve the large normal Files stack when dispatching a compact
    // desktop clipboard client. Its directory scan has its own list buffer.
    if(session.notice && !strcmp(session.notice,os::app::desktop::ContextNotice))return desktopMenu(services,session);
    if(session.notice && !strcmp(session.notice,os::app::desktop::PropertiesNotice))return desktopProperties(services,session);
    if(session.notice && (!strcmp(session.notice,os::search::Notice)||!strcmp(session.notice,os::app::registry::StartNotice)))return desktopSearch(services,session);
    return managerMain(services,session);
}
extern "C" void app_main(unsigned) {os::app::runDocument(documentMain);}
#endif
