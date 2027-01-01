#pragma once
#include "core/gdi_api.h"
namespace os::window {
constexpr unsigned Capacity=WINDOW_CAPACITY, None=Capacity;
inline GdiRect intersect(GdiRect a,GdiRect b) {
    const int x=a.x>b.x?a.x:b.x,y=a.y>b.y?a.y:b.y;
    const int r=a.x+a.w<b.x+b.w?a.x+a.w:b.x+b.w,d=a.y+a.h<b.y+b.h?a.y+a.h:b.y+b.h;
    return {x,y,r>x?r-x:0,d>y?d-y:0};
}
struct Record {
    uint32_t owner{},modalParent{};
    GdiRect frame{},source{};
    bool painted{},minimized{},capture{},refresh{},fileChanged{},dropTarget{},themeChanged{},frameless{};
    char title[32]{};
};
// Stable slots are surface IDs. Never retain an application stack pointer.
class Table {
    Record rows[Capacity]{};
    unsigned order[Capacity]{},count_{},focus_{None};
public:
    unsigned count() const {return count_;}
    unsigned focus() const {return focus_;}
    unsigned atZ(unsigned i) const {return i<count_?order[i]:None;}
    Record* at(unsigned i) {return i<Capacity && rows[i].owner?&rows[i]:nullptr;}
    const Record* at(unsigned i) const {return i<Capacity && rows[i].owner?&rows[i]:nullptr;}
    unsigned find(uint32_t owner) const {for(unsigned i=0;i<Capacity;++i)if(owner && rows[i].owner==owner)return i; return None;}
    unsigned vacant() const {for(unsigned i=0;i<Capacity;++i)if(!rows[i].owner)return i; return None;}
    // Each modal chain contributes exactly one focusable leaf.
    unsigned modalTarget(unsigned i) const {
        for(unsigned depth=0;depth<Capacity;++depth){
            const auto* r=at(i);if(!r)return i;
            unsigned child=None;
            for(unsigned n=count_;n;--n){const auto j=order[n-1];if(rows[j].modalParent==r->owner){child=j;break;}}
            if(child==None)return i;
            i=child;
        }
        return None;
    }
    bool setModal(unsigned child,uint32_t parent){
        auto* c=at(child);const auto p=find(parent);
        if(!c || p==None || child==p || modalTarget(child)!=child || modalTarget(p)!=p)return false;
        for(auto i=p;i!=None;){if(i==child)return false;i=find(rows[i].modalParent);}
        c->modalParent=parent;
        return raise(child);
    }
    bool raise(unsigned i) {
        i=modalTarget(i);
        if(!at(i))return false;
        unsigned pos=0; while(pos<count_ && order[pos]!=i)++pos;
        if(pos==count_)return false;
        for(;pos+1<count_;++pos)order[pos]=order[pos+1];
        order[count_-1]=i; rows[i].minimized=false; focus_=i; return true;
    }
    bool title(unsigned i,const char* title) {
        auto* record=at(i);if(!record || !title)return false;
        auto& r=*record;
        unsigned n=0;
        while(n+1<sizeof(r.title) && title[n]){r.title[n]=title[n];++n;}
        if(title[n]) {
            --n;
            while(n && (uint8_t(title[n])&0xc0)==0x80)--n;
            r.title[n++]='>';
        }
        r.title[n]=0;
        return true;
    }
    unsigned add(uint32_t owner,GdiRect frame,const char* title) {
        const unsigned i=vacant();
        if(!owner || find(owner)!=None || i==None || frame.w<=0 || frame.h<=0 || !title)return None;
        auto& r=rows[i]; r={}; r.owner=owner; r.frame=frame;
        this->title(i,title);
        order[count_++]=i; focus_=i; return i;
    }
    void choose() {
        focus_=None;
        for(unsigned n=count_;n;n--)if(!rows[order[n-1]].minimized && modalTarget(order[n-1])==order[n-1]){focus_=order[n-1];return;}
        if(count_)focus_=order[count_-1]; // minimized input broker
    }
    bool minimize(unsigned i) {if(!at(i) || rows[i].modalParent || modalTarget(i)!=i)return false; rows[i].minimized=true; rows[i].capture=false; choose(); return true;}
    bool remove(unsigned i) {
        if(!at(i))return false;
        unsigned pos=0; while(pos<count_ && order[pos]!=i)++pos;
        if(pos==count_)return false;
        for(;pos+1<count_;++pos)order[pos]=order[pos+1];
        --count_; rows[i]={}; choose(); return true;
    }
    unsigned hit(int x,int y) const {
        for(unsigned n=count_;n;n--) {const auto i=order[n-1]; const auto& r=rows[i]; if(!r.minimized && r.frame.contains(x,y))return i;}
        return None;
    }
};
}

#ifdef OS_KERNEL_GUI
void gui_backend_window_table(os::window::Table*);
#endif
