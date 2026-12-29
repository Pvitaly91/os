#pragma once
#include "core/file_dialog.hpp"
#include "fs/files.hpp"
#include "apps/double_click.hpp"
#include <string.h>

namespace {
using namespace os;
using namespace os::user;
namespace chooser {
int min(int a,int b){return a<b?a:b;}
int max(int a,int b){return a>b?a:b;}
void copy(char* out,const char* in,unsigned cap){
    unsigned n=0;if(in)while(n+1<cap && in[n]){out[n]=in[n];++n;}out[n]=0;
}
char lower(char c){return c>='A' && c<='Z'?char(c+32):c;}
bool matches(const char* name,const char* extensions){
    if(!extensions || !*extensions)return true;
    const char* dot=nullptr;for(const char* p=name;*p;++p)if(*p=='.')dot=p+1;
    if(!dot)return false;
    for(const char* p=extensions;*p;){
        const char* a=dot;while(*p && *p!=';' && *a && lower(*p)==lower(*a)){++p;++a;}
        if(!*a && (!*p || *p==';'))return true;
        while(*p && *p!=';')++p;if(*p)++p;
    }
    return false;
}
struct Layout {
    GdiRect panel,up,all,desktop,drives,previous,next,list,name,filter,accept,cancel;
    unsigned rows,locations;
    explicit Layout(GdiRect r):panel(r){
        int side=r.w>=460?110:76, x=r.x+7, y=r.y+6, w=r.w-14;
        up={x,y+24,43,24};all={x,y+54,side,22};desktop={x,y+78,side,22};
        const int bottom=r.y+r.h-64;
        locations=unsigned(max(1,(bottom-(y+102)-26)/21));
        drives={x,y+102,side,int(locations)*21};
        previous={x,bottom-24,side/2-2,22};next={x+side/2,bottom-24,side-side/2,22};
        list={x+side+6,y+54,w-side-6,bottom-y-54};
        rows=unsigned(max(1,min(int(MaxEntries),(list.h-22)/22)));
        name={x+68,bottom+2,w-68,24};
        filter={x,bottom+30,max(38,w-156),24};
        accept={x+w-148,bottom+30,72,24};cancel={x+w-72,bottom+30,72,24};
    }
};
struct Dialog {
    const FileDialogHost& h;const FileDialogRequest& q;FileDialogResult& result;const OsGdi& g;
    Path directory,confirmation;
    char name[MaxPath]{};
    FileInfo entries[MaxEntries]{};
    uint32_t count=0,first=0,next=Invalid,mask=0;
    unsigned cursor=0,selected=0,scroll=0,pageLimit=0;
    bool filtered=false,hasSelection=false,nameFocus=true,replaceName=false,confirm=false,dirtyPage=true;
    const char* notice=nullptr;
    app::DoubleClick clicks{};
    bool saving()const{return (q.mode&~FileDialogSearchEnabled)==FileSave;}
    bool searchEnabled()const{return (q.mode&FileDialogSearchEnabled)&&q.search;}
    int searchFiles(){
        copy(q.search->directory,directory.text(),sizeof q.search->directory);
        copy(q.search->name,name,sizeof q.search->name);q.search->filtered=filtered;q.search->resume=1;
        return FileDialogSearch;
    }
    GdiRect searchButton(const Layout& l)const{return {l.panel.x+l.panel.w-97,l.up.y,89,24};}
    bool folder(const FileInfo& f)const{return (f.flags&Directory)!=0;}
    bool permitted(const FileInfo& f)const{return folder(f)||!filtered||matches(f.name,q.extensions);}
    void reset(){dirtyPage=true;first=0;selected=0;hasSelection=false;clicks.reset();confirm=false;notice=nullptr;}
    void filename(const char* s,bool selectAll=false){
        copy(name,s,sizeof name);cursor=unsigned(strlen(name));replaceName=selectAll;confirm=false;
    }
    void go(const Path& p){directory=p;reset();filename(nullptr);nameFocus=true;}
    void up(){
        if(!directory.drive())return;
        Path p;if(!directory.root() && directory.child("..",p)!=Error::ok)return;
        go(p);
    }
    char driveAt(unsigned n)const{
        for(unsigned i=0;i<26;++i)if(mask&(1u<<i)){if(!n)return char('A'+i);--n;}
        return 0;
    }
    void openDrive(char drive){
        char p[]={drive,':','\\',0};Path path;if(Path::parse(p,path)==Error::ok)go(path);
    }
    // Use raw directory offsets rather than offsets into a filtered list.
    // Keep just one bounded page, even for a directory with thousands of files.
    void page(unsigned limit){
        count=0;next=Invalid;dirtyPage=false;pageLimit=limit;
        if(!directory.drive()){
            for(unsigned i=first;driveAt(i);++i){
                if(count==limit){next=i;break;}
                FileInfo& f=entries[count++];f={};f.flags=Directory;f.name[0]=driveAt(i);f.name[1]=':';
            }
            return;
        }
        uint32_t at=first;
        FileInfo batch[MaxEntries];
        do {
            ListResult list{};
            if(h.list(directory.text(),at,batch,MaxEntries,&list)!=Ok || list.count>MaxEntries ||
               (list.next!=Invalid && list.next<=at)){notice="Cannot read folder";return;}
            for(unsigned i=0;i<list.count;++i){
                if(!permitted(batch[i]))continue;
                if(count==limit){next=at+i;return;}
                entries[count++]=batch[i];
            }
            at=list.next;
        }while(at!=Invalid);
    }
    void select(unsigned i){
        if(i>=count)return;
        selected=i;hasSelection=true;nameFocus=false;
        if(folder(entries[i]))filename(nullptr);
        else filename(entries[i].name);
        notice=nullptr;
    }
    void turn(int direction,unsigned limit){
        if(direction>0){if(next==Invalid)return;first=next;}
        else {
            if(!first)return;
            const uint32_t target=first;first=0;
            // Rescan only on paging backwards; no arbitrary history limit.
            for(;;){page(limit);if(next==Invalid || next>=target)break;first=next;}
        }
        hasSelection=false;clicks.reset();confirm=false;filename(nullptr);
        page(limit);if(count)select(direction>0?0:count-1);
    }
    void edit(int k){
        unsigned n=unsigned(strlen(name));
        if(replaceName && (k==K_BACK || k==K_DELETE || (k>=32 && k<127))){filename(nullptr);n=0;}
        replaceName=false;
        if(k==K_HOME)cursor=0;
        else if(k==K_END)cursor=n;
        else if(k==K_LEFT && cursor){do{--cursor;}while(cursor && (uint8_t(name[cursor])&0xc0)==0x80);}
        else if(k==K_RIGHT && cursor<n){do{++cursor;}while(cursor<n && (uint8_t(name[cursor])&0xc0)==0x80);}
        else if(k==K_BACK && cursor){unsigned end=cursor;do{--cursor;}while(cursor && (uint8_t(name[cursor])&0xc0)==0x80);for(unsigned i=0;i<=n-end;++i)name[cursor+i]=name[end+i];}
        else if(k==K_DELETE && cursor<n){unsigned end=cursor;do{++end;}while(end<n && (uint8_t(name[end])&0xc0)==0x80);for(unsigned i=0;i<=n-end;++i)name[cursor+i]=name[end+i];}
        else if(k>=32 && k<127 && n+1<sizeof name){for(unsigned i=n+1;i>cursor;--i)name[i]=name[i-1];name[cursor++]=char(k);}
        else return;
        hasSelection=false;clicks.reset();confirm=false;notice=nullptr;
    }
    bool resolve(Path& p){
        if(name[0] && name[1]==':'){
            if(!name[2]){char drive[]={name[0],':','\\',0};return Path::parse(drive,p)==Error::ok;}
            return Path::parse(name,p)==Error::ok;
        }
        if(!directory.drive() || !*name)return false;
        return directory.child(name,p)==Error::ok;
    }
    int accept(){
        if(hasSelection && !nameFocus && selected<count && folder(entries[selected])){
            if(!directory.drive()){openDrive(entries[selected].name[0]);return -3;}
            Path p;if(directory.child(entries[selected].name,p)==Error::ok)go(p);return -3;
        }
        Path p;
        if(!resolve(p)){notice="Enter a valid file name or path";return -3;}
        if(!(mask&(1u<<unsigned(p.drive()-'A')))){notice="Drive not available";return -3;}
        if(p.root()){go(p);return -3;}
        FileInfo entry{};uint32_t rc=h.stat(p.text(),&entry);
        if(rc==Ok && folder(entry)){go(p);return -3;}
        if(!saving()){
            if(rc!=Ok){notice="File not found";return -3;}
            if(filtered && !matches(p.name(),q.extensions)){notice="File does not match filter";return -3;}
        } else {
            if(rc!=Ok && rc!=uint32_t(Error::notFound)){notice="Cannot access file";return -3;}
            // Check destination parent so a mistyped directory cannot be saved.
            Path parent;
            if(p.child("..",parent)!=Error::ok){notice="Invalid destination";return -3;}
            FileInfo info{};
            if(!parent.root() && (h.stat(parent.text(),&info)!=Ok || !folder(info))){notice="Destination folder not found";return -3;}
            if(rc==Ok){
                if(entry.flags&(ReadOnly|Hidden|System)){notice="File is protected";return -3;}
                if(!confirm || strcmp(confirmation.text(),p.text())){
                    confirmation=p;confirm=true;notice="File exists. Confirm Replace or cancel.";return -3;
                }
                result.replace=1;
            }
        }
        copy(result.path,p.text(),sizeof result.path);
        return FileDialogAccept;
    }
    void button(GdiRect r,const char* label,bool active=true){
        g.paint(r,active?0xdce7ef:0xeef1f4);g.fill(r.x,r.y+r.h-1,r.w,1,0xaebdca);
        g.label(r.x+4,r.y+max(0,(r.h-GUI_FONT_H)/2),r.w-8,active?0x23394f:0x85949e,label);
    }
    void paint(const Layout& l){
        auto r=l.panel;g.paint(r,0xf4f7fa);g.fill(r.x,r.y,r.w,2,0x55d6c4);
        g.caption(r.x+9,r.y+7,r.w-18,0x253b50,saving()?"Save file":"Open file");
        button(l.up,"Up",directory.drive()!=0);
        GdiRect address{l.up.x+l.up.w+5,l.up.y,r.w-l.up.w-24-(searchEnabled()?94:0),24};
        g.paint(address,0xffffff);g.label(address.x+5,address.y+5,address.w-10,0x253b50,directory.drive()?directory.text():"All drives");
        if(searchEnabled())button(searchButton(l),"Search F3");
        button(l.all,"All drives");button(l.desktop,"Desktop");
        for(unsigned i=0;i<l.locations;++i){
            char drive=driveAt(scroll+i);if(!drive)break;char label[]={drive,':',0};
            GdiRect b{l.drives.x,l.drives.y+int(i)*21,l.drives.w,21};
            button(b,label);if(directory.drive()==drive)g.fill(b.x,b.y,3,b.h,0x48cbbd);
        }
        g.paint(l.list,0xffffff);g.paint({l.list.x,l.list.y,l.list.w,22},0xd2e0ea);
        const int typeW=l.list.w>=260?72:0;
        g.label(l.list.x+5,l.list.y+4,l.list.w-typeW-10,0x253b50,"Name");
        if(typeW)g.label(l.list.x+l.list.w-typeW,l.list.y+4,typeW,0x253b50,"Type");
        for(unsigned i=0;i<count && i<l.rows;++i){
            GdiRect row{l.list.x,l.list.y+22+int(i)*22,l.list.w,22};
            if(i==selected && hasSelection)g.paint(row,0xc0dde9);
            else if(i&1)g.paint(row,0xf0f4f7);
            if(folder(entries[i])){
                g.fill(row.x+6,row.y+6,15,11,0xe0a747);g.fill(row.x+6,row.y+3,7,4,0xe8bc6a);
            } else {
                g.fill(row.x+8,row.y+3,11,15,0xe2eaf1);g.fill(row.x+10,row.y+7,7,1,0x7590a7);
                g.fill(row.x+10,row.y+10,7,1,0x7590a7);
            }
            g.label(row.x+26,row.y+4,row.w-typeW-30,0x253b50,entries[i].name);
            if(typeW)g.label(row.x+row.w-typeW,row.y+4,typeW,0x526a7c,
                folder(entries[i])?(directory.drive()?"Folder":"Drive"):"File");
        }
        if(!count)g.label(l.list.x+6,l.list.y+26,l.list.w-12,0x657a8b,"No matching items");
        button(l.previous,"Prev",first!=0);button(l.next,"Next",next!=Invalid);
        g.label(l.name.x-68,l.name.y+5,66,0x253b50,"Name:");
        g.paint(l.name,0xffffff);g.fill(l.name.x,l.name.y+l.name.h-1,l.name.w,1,nameFocus?0x3696aa:0xbac8d4);
        unsigned visible=unsigned(max(1,(l.name.w-12)/GUI_FONT_W)),start=cursor>=visible?cursor-visible+1:0;
        while(start<cursor && (uint8_t(name[start])&0xc0)==0x80)++start;
        if(nameFocus && replaceName)g.paint({l.name.x+3,l.name.y+2,l.name.w-6,l.name.h-4},0xc0dde9);
        g.label(l.name.x+5,l.name.y+5,l.name.w-10,0x253b50,name+start);
        if(nameFocus && !replaceName){unsigned cells=0;for(unsigned i=start;i<cursor;++i)if((uint8_t(name[i])&0xc0)!=0x80)++cells;
            g.fill(l.name.x+5+int(cells)*GUI_FONT_W,l.name.y+5,1,GUI_FONT_H,0x327da7);}
        button(l.filter,filtered?q.filterLabel:"All files (*.*)");
        button(l.accept,confirm?"Replace":saving()?"Save":"Open");button(l.cancel,"Cancel");
        if(notice)g.label(r.x+100,r.y+7,r.w-108,confirm?0x9e4d19:0xa03540,notice);
    }
    int run(){
        mask=h.drives();if(mask>0x03ffffff)return FileDialogError;filtered=q.filterLabel && q.extensions && *q.extensions;
        const bool resume=searchEnabled()&&q.search->resume;
        const char* initial=resume?q.search->directory:q.directory;
        Path p;if(initial && *initial && Path::parse(initial,p)==Error::ok && (mask&(1u<<unsigned(p.drive()-'A'))))directory=p;
        else if(resume&&!q.search->directory[0])directory={};
        else if(mask&(1u<<2))Path::parse("C:\\",directory);
        else if(driveAt(0)){char root[]={driveAt(0),':','\\',0};Path::parse(root,directory);}
        if(resume)filtered=q.search->filtered!=0;
        const char* initialName=resume?q.search->name:q.name;
        filename(initialName,initialName&&*initialName);
        for(;;){
            GdiRect r{};if(!h.begin(h.context,&r) || r.w<218 || r.h<176)return FileDialogError;
            const Layout l(r);if(dirtyPage || pageLimit!=l.rows){if(pageLimit && pageLimit!=l.rows)reset();page(l.rows);}if(selected>=count)hasSelection=false;
            paint(l);if(!h.present(h.context))return FileDialogError;
            for(;;){
                Pointer pt{};const int k=h.event(h.context,&pt);
                if(k==K_ESC)return FileDialogCancel;
                if(k==K_F10)return FileDialogPower;
                if(k==FileDialogWindowClosed)return FileDialogClosed;
                if(k<0)return FileDialogError;
                if(k==K_WINDOW_REFRESH)break;
                if(k==K_ENTER){int rc=accept();if(rc>=0)return rc;break;}
                if(k==K_F3&&searchEnabled())return searchFiles();
                if(k==K_F5){clicks.reset();dirtyPage=true;break;}
                if(k==K_F6){if(q.filterLabel && q.extensions){filtered=!filtered;reset();}break;}
                if(k==K_TAB){nameFocus=!nameFocus;replaceName=false;if(!nameFocus && !hasSelection && count)select(0);break;}
                if(k==K_UP || k==K_DOWN || k==K_PAGEUP || k==K_PAGEDOWN){
                    if(k==K_PAGEUP || k==K_PAGEDOWN)turn(k==K_PAGEUP?-1:1,l.rows);
                    else if(count){
                        if(!hasSelection)select(0);
                        else if(k==K_UP && selected==0)turn(-1,l.rows);
                        else if(k==K_DOWN && selected+1==count)turn(1,l.rows);
                        else select(k==K_UP?selected-1:selected+1);
                    }
                    break;
                }
                if(k==K_POINTER){
                    clicks.observe(pt);if(!(pt.pressed&1))continue;
                    if(l.cancel.contains(pt.x,pt.y))return FileDialogCancel;
                    if(searchEnabled()&&searchButton(l).contains(pt.x,pt.y))return searchFiles();
                    if(l.accept.contains(pt.x,pt.y)){int rc=accept();if(rc>=0)return rc;break;}
                    if(l.up.contains(pt.x,pt.y)){up();break;}
                    if(l.all.contains(pt.x,pt.y)){go(Path{});scroll=0;break;}
                    if(l.desktop.contains(pt.x,pt.y)){Path desk;FileInfo f{};if(Path::parse("C:\\Desktop",desk)==Error::ok &&
                          h.stat(desk.text(),&f)==Ok && folder(f))go(desk);else notice="Desktop unavailable";break;}
                    if(l.drives.contains(pt.x,pt.y)){char drive=driveAt(scroll+unsigned(pt.y-l.drives.y)/21);if(drive)openDrive(drive);break;}
                    if(l.previous.contains(pt.x,pt.y)){turn(-1,l.rows);break;}
                    if(l.next.contains(pt.x,pt.y)){turn(1,l.rows);break;}
                    if(l.name.contains(pt.x,pt.y)){nameFocus=true;hasSelection=false;replaceName=false;confirm=false;cursor=unsigned(strlen(name));break;}
                    if(l.filter.contains(pt.x,pt.y)){if(q.filterLabel&&q.extensions){filtered=!filtered;reset();}break;}
                    if(l.list.contains(pt.x,pt.y) && pt.y>=l.list.y+22){
                        unsigned i=unsigned(pt.y-l.list.y-22)/22;
                        if(i<count){bool twice=clicks.press(i,pt,h.ticks());select(i);if(twice){int rc=accept();if(rc>=0)return rc;}}
                        break;
                    }
                    continue;
                }
                if(k==K_BACK && !nameFocus){up();break;}
                if(k>=32 && k<127 && !nameFocus){filename(nullptr);hasSelection=false;nameFocus=true;}
                if(nameFocus){edit(k);break;}
            }
        }
    }
};
}
int fileDialog(const FileDialogHost* host,const FileDialogRequest* request,FileDialogResult* result,const OsGdi& graphics){
    if(!host || !request || !result || !host->begin || !host->present || !host->event ||
       !host->drives || !host->list || !host->stat || !host->ticks ||
       ((request->mode&~FileDialogSearchEnabled)!=FileOpen && (request->mode&~FileDialogSearchEnabled)!=FileSave) ||
       ((request->mode&FileDialogSearchEnabled)&&!request->search))return FileDialogError;
    *result={};chooser::Dialog dialog{*host,*request,*result,graphics};return dialog.run();
}
}
