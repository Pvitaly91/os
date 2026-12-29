#pragma once
#include "apps/file_properties_api.hpp"

namespace os::properties {
// Independent dialog process, one bounded directory page per step. Memory
// scales with current depth, not number of files; no recursive call stack.
class FolderScan {
    struct Frame {Frame* parent;Path path;uint32_t first;};
    Frame* top{};uint32_t revision{},mask{};
    bool push(const Path& p){auto* f=static_cast<Frame*>(user::allocate(sizeof(Frame)));if(!f)return false;*f={top,p,0};top=f;return true;}
    void pop(){auto* f=top;top=f->parent;user::release(f);}
    void fail(uint32_t e){result=e;while(top)pop();}
    bool unchanged(){user::FileWatchResult r{};auto rc=user::fileWatch(revision,mask,r,0);if(rc!=user::Ok || r.changed){fail(rc==user::Ok?uint32_t(Error::conflict):rc);return false;}return true;}
public:
    uint64_t bytes{},files{},folders{};uint32_t result{};
    bool active()const{return top!=nullptr;}
    ~FolderScan(){while(top)pop();}
    void reset(){while(top)pop();bytes=files=folders=0;result=user::Ok;}
    void start(const Path& p){while(top)pop();bytes=files=folders=0;result=user::Ok;mask=1u<<(p.drive()-'A');user::FileWatchResult r{};
        result=user::fileWatch(0,mask,r,0);revision=r.revision;if(result==user::Ok && !push(p))result=user::OutOfMemory;}
    void step(){
        if(!top || !unchanged())return;
        if(top->first==user::Invalid){pop();return;}
        user::FileInfo rows[user::MaxEntries]{};user::ListResult page{};
        const user::ListRequest q{user::address(top->path.text()),top->first,user::address(rows),user::MaxEntries,user::address(&page)};
        const auto rc=user::invoke(user::Call::FileList,user::address(&q));if(rc!=user::Ok){fail(rc);return;}
        if(!unchanged())return;
        if(page.count>user::MaxEntries || (page.next!=user::Invalid && (!page.count || page.next!=top->first+page.count))){fail(user::Invalid);return;}
        for(unsigned i=0;i<page.count;++i){const auto& f=rows[i];
            if(!f.name[0] || strchr(f.name,'\\') || strchr(f.name,'/') || !strcmp(f.name,".") || !strcmp(f.name,"..")){fail(user::Invalid);return;}
            if(f.flags&user::Directory){Path child;if(top->path.child(f.name,child)!=Error::ok){fail(uint32_t(Error::tooLong));return;}
                top->first=(i+1==page.count)?page.next:top->first+i+1;
                if(!push(child)){fail(user::OutOfMemory);return;}++folders;return;
            }
            if(f.size>~uint64_t(0)-bytes){fail(user::BadArgument);return;}bytes+=f.size;++files;
        }
        top->first=page.next;if(page.next==user::Invalid)pop();
    }
};
}
