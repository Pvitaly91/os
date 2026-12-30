#pragma once
#include "apps/file_search_api.hpp"
#include "apps/double_click.hpp"

namespace os::search {
// The search iterator has no result limit. The UI retains a bounded snapshot
// so a query matching an entire disk cannot consume all RAM on a small PC.
class Results {
    struct Chunk {Chunk* next;unsigned used;Result rows[12];};
    Chunk* head{},*tail{};unsigned count{},bytes{};
public:
    static constexpr unsigned Budget=1024*1024;
    ~Results(){clear();}
    void clear(){while(head){auto* p=head;head=p->next;user::release(p);}tail=nullptr;count=bytes=0;}
    unsigned size()const{return count;}
    bool append(const Result& r){
        if(!tail||tail->used==12){
            if(bytes>Budget-sizeof(Chunk))return false;
            auto* p=static_cast<Chunk*>(user::allocate(sizeof(Chunk)));if(!p)return false;
            p->next=nullptr;p->used=0;if(tail)tail->next=p;else head=p;tail=p;bytes+=sizeof(Chunk);
        }
        tail->rows[tail->used++]=r;++count;return true;
    }
    const Result* at(unsigned i)const{for(auto* p=head;p;p=p->next){if(i<p->used)return &p->rows[i];i-=p->used;}return nullptr;}
};
template<class Window> class SearchView {
    Window& v;bool choosing;Path& choice;
    Ring3 backend{};FileSearch search{backend};Results results{};
    char scope[user::MaxPath]{},name[128]{},ext[96]{},low[21]{},high[21]{},from[11]{},through[11]{};
    unsigned focus=1,cursor{},selected{},top{},lastDraw{};bool all=false,filters=true,limited=false,closed=false,accepted=false;
    bool closeOwner=false;
    const char* notice=nullptr;
    app::DoubleClick clicks{};
    static constexpr uint32_t Background=0xf3f7fa,Ink=0x253b50,Muted=0x526b80,Accent=0x43cab6;
    int w()const{return int(v.win.width);}int h()const{return int(v.win.height);}
    char* field(unsigned i){switch(i){case 0:return scope;case 1:return name;case 2:return ext;case 3:return low;case 4:return high;case 5:return from;default:return through;}}
    unsigned capacity(unsigned i)const{switch(i){case 0:return sizeof scope;case 1:return sizeof name;case 2:return sizeof ext;case 3:return sizeof low;case 4:return sizeof high;case 5:return sizeof from;default:return sizeof through;}}
    GdiRect fieldRect(unsigned i)const{
        int col=(w()-26)/2;
        if(!i)return {10,24,w()-20,23};
        return {10+int((i-1)%2)*(col+6),75+int((i-1)/2)*51,col,23};
    }
    GdiRect button(unsigned i,unsigned n)const{const int a=w()-16;return {8+int(i)*a/int(n),h()-30,int(i+1)*a/int(n)-int(i)*a/int(n)-4,24};}
    unsigned visible()const{const int n=(h()-(h()>=240?106:83))/35;return n>0?unsigned(n):1;}
    void label(int x,int y,int width,const char* s,uint32_t c=Ink){if(width>0)v.gdi.draw.label(x,y,width,c,s);}
    void selectField(unsigned i){focus=i;cursor=unsigned(strlen(field(i)));all=true;notice=nullptr;}
    void edit(unsigned key){
        char* p=field(focus);unsigned n=unsigned(strlen(p));
        if(key==K_SELECT_ALL){all=true;return;}
        if(key==K_HOME){cursor=0;all=false;return;}if(key==K_END){cursor=n;all=false;return;}
        if(key==K_LEFT){if(cursor){--cursor;while(cursor&&(uint8_t(p[cursor])&0xc0)==0x80)--cursor;}all=false;return;}
        if(key==K_RIGHT){if(cursor<n){++cursor;while(cursor<n&&(uint8_t(p[cursor])&0xc0)==0x80)++cursor;}all=false;return;}
        if(all&&(key==K_BACK||key==K_DELETE||(key>=32&&key<127))){p[0]=0;n=cursor=0;}
        all=false;
        if(key==K_BACK&&cursor){unsigned k=cursor;--cursor;while(cursor&&(uint8_t(p[cursor])&0xc0)==0x80)--cursor;for(unsigned i=k;i<=n;++i)p[cursor+i-k]=p[i];}
        else if(key==K_DELETE&&cursor<n){unsigned k=cursor+1;while(k<n&&(uint8_t(p[k])&0xc0)==0x80)++k;for(unsigned i=k;i<=n;++i)p[cursor+i-k]=p[i];}
        else if(key>=32&&key<127&&n+1<capacity(focus)){for(unsigned i=n+1;i>cursor;--i)p[i]=p[i-1];p[cursor++]=char(key);}
        notice=nullptr;
    }
    bool begin(){
        Path directory;if(scope[0]&&Path::parse(scope,directory)!=Error::ok){notice="Scope must be an absolute folder, or empty for all drives";return false;}
        Filter f{};user::modalCopy(f.name,sizeof f.name,name);user::modalCopy(f.extensions,sizeof f.extensions,ext);
        if((low[0]&&!number(low,f.minimum))||(high[0]&&!number(high,f.maximum))||f.maximum<f.minimum){notice="Enter valid byte limits (min <= max)";return false;}
        if(!date(from,f.from)||!date(through,f.through)||(f.from&&f.through&&f.from>f.through)){notice="Enter valid dates YYYY-MM-DD (from <= to)";return false;}
        results.clear();selected=top=0;limited=false;notice=nullptr;clicks.reset();
        const auto rc=search.start(directory,f);if(rc!=user::Ok){notice="Cannot start search: check folder, drive and free RAM";return false;}
        filters=false;user::log("SEARCH START\r\n");return true;
    }
    void report(){
        char b[128];auto* p=properties::add(b,"SEARCH END matches=");p=properties::number(p,search.matches);
        p=properties::add(p," visited=");p=properties::number(p,search.visited);p=properties::add(p," skipped=");
        p=properties::number(p,search.skipped);p=properties::add(p," error=");p=properties::number(p,search.error);properties::add(p,"\r\n");user::log(b);
    }
    void cancel(){if(search.active()){search.cancel();user::log("SEARCH CANCEL\r\n");report();}}
    void choose(){
        const auto* a=results.at(selected);if(!a)return;user::FileDetails current{};
        const auto rc=user::fileDetails(a->path,current);if(rc!=user::Ok){notice="Result no longer available; search again";return;}
        if(choosing){choice=a->path;accepted=closed=true;return;}
        const auto opened=reveal(a->path);notice=opened==user::Ok?"Opened in Files":"Cannot open location";
        if(opened==user::Ok)user::log("SEARCH REVEAL\r\n");
    }
    void paintFilters(){
        auto& g=v.gdi.draw;
        const char* labels[]={"Look in (empty = all drives)","Name (contains, * or ?)","Extensions (txt;log)","Minimum bytes","Maximum bytes","Modified from (YYYY-MM-DD)","Modified to (YYYY-MM-DD)"};
        // Very short windows can still edit every filter with Tab; show one
        // focused field instead of overlapping the form and its buttons.
        const bool compact=h()<248;
        for(unsigned i=0;i<7;++i){
            if(compact&&i!=focus)continue;auto r=compact?GdiRect{10,46,w()-20,23}:fieldRect(i);
            label(r.x,r.y-17,r.w,labels[i],Muted);g.paint(r,0xffffff);g.fill(r.x,r.y+r.h-1,r.w,2,focus==i?Accent:0xbacbd7);
            const char* s=field(i);unsigned start=0;
            if(focus==i){unsigned cells=unsigned(r.w>16?(r.w-12)/GUI_FONT_W:1);if(cursor>=cells)start=cursor-cells+1;while(start<cursor&&(uint8_t(s[start])&0xc0)==0x80)++start;
                if(all)g.fill(r.x+3,r.y+2,r.w-6,r.h-4,0xc0dde9);}
            label(r.x+5,r.y+4,r.w-10,s+start);
            if(focus==i&&!all){unsigned cells=0;for(unsigned k=start;k<cursor;++k)if((uint8_t(s[k])&0xc0)!=0x80)++cells;g.fill(r.x+5+int(cells)*GUI_FONT_W,r.y+4,1,GUI_FONT_H,0x32869a);}
        }
        label(10,h()-49,w()-20,notice?notice:compact?"Tab changes filter; empty fields match everything":"Empty filters match everything. Search includes files and folders.",notice?0xa03540:Muted);
        v.gui.ui.button(button(0,3),"Search F5",true);v.gui.ui.button(button(1,3),"Results",results.size()!=0);v.gui.ui.button(button(2,3),"Close Esc",true);
    }
    void paintResults(){
        auto& g=v.gdi.draw;char line[128];auto* p=properties::number(line,results.size());p=properties::add(p," matches  |  ");p=properties::number(p,search.visited);properties::add(p," examined");
        label(10,7,w()-20,line);
        const unsigned per=visible();if(selected<top)top=selected;if(selected>=top+per)top=selected-per+1;
        for(unsigned i=top;i<results.size()&&i-top<per;++i){
            const auto* a=results.at(i);if(!a)break;const int y=29+int(i-top)*35;
            g.fill(8,y,w()-16,34,i==selected?0xc0dde9:i&1?0xe7edf2:0xffffff);
            const bool dir=(a->flags&user::Directory)!=0;const int meta=w()>=460?150:0;
            g.fill(13,y+5,dir?15:11,12,dir?0xe3ad48:0x809fb1);
            label(34,y+3,w()-44-meta,a->path.name());
            label(34,y+18,w()-44,a->path.text(),Muted);
            if(meta){char data[64];if(dir)properties::add(data,"Folder");else properties::size(a->size,data);label(w()-meta-8,y+3,meta,data,Muted);}
        }
        if(!results.size())label(12,38,w()-24,search.active()?"Searching...":"No results",Muted);
        const auto* a=results.at(selected);char modifiedText[64]{};
        if(a){char d[32];properties::date(a->modified,true,d);auto* q=properties::add(modifiedText,"Modified: ");properties::add(q,d);}
        const char* status=notice?notice:limited?"Result memory limit reached; refine the query":search.active()?"Searching...  Esc cancels":search.canceled?"Search canceled; partial results":search.error?"Search incomplete (files changed or read error)":search.skipped?"Search complete; some entries could not be read":"Search complete";
        label(10,h()-53,w()-20,status,search.error||limited?0xa03540:Muted);
        if(a&&h()>=240)label(10,h()-69,w()-20,modifiedText,Muted);
        v.gui.ui.button(button(0,4),"Filters F2",true);v.gui.ui.button(button(1,4),search.active()?"Stop Esc":"Search F5",true);
        v.gui.ui.button(button(2,4),choosing?"Choose":"Open location",a!=nullptr);v.gui.ui.button(button(3,4),"Close",true);
    }
    bool draw(){
        if(!v.acquire())return false;v.gdi.draw.fill(0,0,w(),h(),Background);v.gdi.draw.fill(0,0,w(),2,Accent);
        if(filters)paintFilters();else paintResults();lastDraw=user::ticks();return v.present();
    }
    void key(unsigned k){
        if(filters){
            if(k==K_ESC){closed=true;return;}if(k==K_ENTER||k==K_F5){begin();return;}
            if(k==K_TAB){selectField((focus+1)%7);return;}edit(k);return;
        }
        if(k==K_ESC){if(search.active())cancel();else closed=true;return;}
        if(k==K_F2){cancel();filters=true;notice=nullptr;return;}
        if(k==K_F5){if(search.active())cancel();else begin();return;}
        if(k==K_ENTER){choose();return;}
        if(k==K_UP&&selected)--selected;else if(k==K_DOWN&&selected+1<results.size())++selected;
        else if(k==K_HOME)selected=0;else if(k==K_END&&results.size())selected=results.size()-1;
        else if(k==K_PAGEUP)selected=selected>visible()?selected-visible():0;
        else if(k==K_PAGEDOWN&&results.size()){selected+=visible();if(selected>=results.size())selected=results.size()-1;}
        clicks.reset();
    }
    void pointer(const user::WindowEvent& e){
        Pointer p{};p.x=e.x;p.y=e.y;p.pressed=e.pressed;p.buttons=e.buttons;clicks.observe(p);if(!(e.pressed&1))return;
        if(filters){
            if(button(0,3).contains(e.x,e.y)){begin();return;}
            if(button(1,3).contains(e.x,e.y)&&results.size()){filters=false;notice=nullptr;return;}
            if(button(2,3).contains(e.x,e.y)){closed=true;return;}
            if(h()>=248)for(unsigned i=0;i<7;++i)if(fieldRect(i).contains(e.x,e.y)){selectField(i);return;}
            return;
        }
        if(button(0,4).contains(e.x,e.y)){cancel();filters=true;notice=nullptr;return;}
        if(button(1,4).contains(e.x,e.y)){if(search.active())cancel();else begin();return;}
        if(button(2,4).contains(e.x,e.y)){choose();return;}
        if(button(3,4).contains(e.x,e.y)){closed=true;return;}
        if(e.y>=29&&e.y<h()-70){auto i=top+unsigned(e.y-29)/35;if(i<results.size()){selected=i;if(clicks.press(i,p,user::ticks()))choose();}}
    }
public:
    SearchView(Window& window,const char* initial,const char* extensions,bool select,Path& selectedPath):v(window),choosing(select),choice(selectedPath){
        user::modalCopy(scope,sizeof scope,initial);user::modalCopy(ext,sizeof ext,extensions);selectField(1);}
    bool ownerClosed()const{return closeOwner;}
    bool run(){
        user::log("SEARCH UI READY\r\n");if(!draw()){closeOwner=true;return false;}
        while(!closed&&!user::stopRequested()){
            user::WindowEvent e{};const auto rc=user::windowEvent(v.win.handle,e,search.active()?0:user::WindowForever);
            if(rc==user::Ok){
                if(e.kind==user::WinClose){closed=closeOwner=true;break;}
                if(e.kind==user::WinResize||e.kind==user::WinInputReset){if(user::windowInfo(v.win.handle,v.win)!=user::Ok){closeOwner=true;return false;}}
                else if(e.kind==user::WinKey)key(e.key);
                else if(e.kind==user::WinPointer)pointer(e);
                if(closed)break;if(!draw()){closeOwner=true;return false;}
            }else if(rc!=user::Empty&&rc!=user::Timeout){closeOwner=true;return false;}
            if(search.active()){
                Result r{};const auto action=search.step(r);
                if(action==Step::Match&&!results.append(r)){limited=true;search.cancel();}
                if(!search.active()){report();if(!draw()){closeOwner=true;return false;}}
                else if(user::ticks()-lastDraw>=5&&!draw()){closeOwner=true;return false;}
                user::yield();
            }
        }
        cancel();return accepted;
    }
};
}
