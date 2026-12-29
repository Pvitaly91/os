#pragma once
#include "apps/user_api.hpp"
#include "apps/file_open.hpp"
#include "core/clipboard_protocol.hpp"
#include <string.h>

namespace os::app {
// Paths, not row numbers: pagination, sorting and refresh cannot change
// which items a selection refers to. A failed bulk selection is atomic.
class FileSelection {
    char* data{};
    unsigned n{},capacity{};
    Path anchor{};
    bool reserve(){
        if(n<capacity)return true;
        if(capacity==clipboard::MaxItems)return false;
        const unsigned next=capacity?capacity*2:8;
        auto* p=static_cast<char*>(user::allocate(next*PathCapacity));
        if(!p)return false;
        if(n)memcpy(p,data,n*PathCapacity);
        if(data)user::release(data);
        data=p;capacity=next;return true;
    }
    static uint32_t driveMask(const Path& dir){return dir.drive()>='A' && dir.drive()<='Z'?1u<<(dir.drive()-'A'):0;}
    static bool revision(const Path& dir,uint32_t& value){
        user::FileWatchResult r{};const auto mask=driveMask(dir);
        if(!mask || user::fileWatch(0,mask,r,0)!=user::Ok)return false;
        value=r.revision;return true;
    }
    static bool unchanged(const Path& dir,uint32_t since){
        user::FileWatchResult r{};return user::fileWatch(since,driveMask(dir),r,0)==user::Ok && !r.changed;
    }
    void swap(FileSelection& b){
        auto* p=data;data=b.data;b.data=p;
        auto c=capacity;capacity=b.capacity;b.capacity=c;
        c=n;n=b.n;b.n=c;
        auto a=anchor;anchor=b.anchor;b.anchor=a;
        const bool x=active;active=b.active;b.active=x;
    }
public:
    bool active=false;
    FileSelection()=default;
    FileSelection(const FileSelection&)=delete;
    FileSelection& operator=(const FileSelection&)=delete;
    ~FileSelection(){if(data)user::release(data);}
    unsigned count()const{return n;}
    const char* at(unsigned i)const{return data+i*PathCapacity;}
    unsigned index(const Path& p)const{
        for(unsigned i=0;i<n;++i)if(file_open::same(at(i),p.text()))return i;
        return n;
    }
    bool contains(const Path& p)const{return index(p)!=n;}
    void reset(bool explicitEmpty=false){n=0;anchor={};active=explicitEmpty;}
    bool append(const Path& p){
        if(!p.drive() || p.root() || !reserve())return false;
        memcpy(data+n*PathCapacity,p.text(),strlen(p.text())+1);++n;active=true;return true;
    }
    bool one(const Path& p){
        if(!capacity && !reserve())return false;
        reset(true);anchor=p;return append(p);
    }
    bool toggle(const Path& p,const Path& previous){
        if(!active){if(previous.drive()){if(!one(previous))return false;}else reset(true);}
        auto i=index(p);
        if(i<n){--n;for(;i<n;++i)memcpy(data+i*PathCapacity,data+(i+1)*PathCapacity,PathCapacity);}
        else if(!append(p))return false;
        anchor=p;return true;
    }
    // A range is reconstructed from the directory order, including pages
    // that are not displayed. The anchor is itself an absolute path.
    bool range(const Storage& fs,const Path& dir,const Path& target,const Path& previous){
        const Path& origin=anchor.drive()?anchor:previous;
        if(!origin.drive())return one(target);
        uint32_t since;if(!revision(dir,since))return false;
        struct Find {const char* a;const char* b;unsigned i=0,first=~0u,last=~0u;} f{origin.name(),target.name()};
        if(fs.list(dir,[](void* v,const Entry& e){
            auto& x=*static_cast<Find*>(v);
            if(file_open::same(e.name,x.a))x.first=x.i;
            if(file_open::same(e.name,x.b))x.last=x.i;
            ++x.i;return x.first==~0u || x.last==~0u;
        },&f)!=Error::ok || f.first==~0u || f.last==~0u)return false;
        FileSelection next;
        if(!next.collect(fs,dir,f.first<f.last?f.first:f.last,f.first>f.last?f.first:f.last) || !unchanged(dir,since))return false;
        next.anchor=origin;swap(next);return true;
    }
    bool collect(const Storage& fs,const Path& dir,unsigned first=0,unsigned last=~0u){
        uint32_t since;if(!revision(dir,since))return false;
        FileSelection next;next.active=true;
        struct Scan {FileSelection* self;const Path* dir;unsigned first,last,i=0;bool ok=true;} s{&next,&dir,first,last};
        auto rc=fs.list(dir,[](void* v,const Entry& e){
            auto& x=*static_cast<Scan*>(v);const unsigned i=x.i++;
            if(i>x.last)return false;
            if(i>=x.first){Path p;if(x.dir->child(e.name,p)!=Error::ok || !x.self->append(p)){x.ok=false;return false;}}
            return true;
        },&s);
        if(rc!=Error::ok || !s.ok || !unchanged(dir,since))return false;
        if(next.n)Path::parse(next.at(0),next.anchor);
        swap(next);return true;
    }
    bool collectMask(const Storage& fs,const Path& dir,unsigned top,unsigned page,unsigned mask,bool all){
        FileSelection next;next.active=true;
        struct Scan{FileSelection* self;const Path* dir;unsigned top,page,mask,i;bool all,ok;}s{&next,&dir,top,page,mask,0,all,true};
        auto rc=fs.list(dir,[](void* v,const Entry& e){
            auto& x=*static_cast<Scan*>(v);const unsigned i=x.i++;
            bool selected=i>=x.top && i-x.top<x.page?(x.mask&(1u<<(i-x.top)))!=0:x.all;
            if(selected){Path p;if(x.dir->child(e.name,p)!=Error::ok || !x.self->append(p)){x.ok=false;return false;}}
            return true;
        },&s);
        if(rc!=Error::ok || !s.ok)return false;
        swap(next);return true;
    }
};
}
