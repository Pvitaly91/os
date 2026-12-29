#pragma once
#include "core/file_search.hpp"
#include "fs/files.hpp"

namespace os::search {
struct Result { Path path;uint64_t size;uint32_t flags,modified; };
enum class Step { Progress,Match,Finished };
// Backend supplies the existing bounded read-only filesystem and heap APIs.
// One incremental step performs at most one directory page read or one stat,
// plus lightweight revision checks. The caller owns all retained results.
template<class Backend> class Cursor {
    struct Frame { Frame* parent;Path directory;uint32_t first; };
    Backend& api;
    Frame* top{};
    user::FileInfo local{},*rows=nullptr;
    user::ListResult page{};
    unsigned capacity=1,index=0;
    bool loaded=false,running=false;
    uint32_t mask=0,remaining=0,revision=0;
    Filter filter{};
    void clearFrames(){while(top){auto* f=top;top=f->parent;api.release(f);}loaded=false;}
    void freeRows(){if(rows&&rows!=&local)api.release(rows);rows=nullptr;}
    void finish(uint32_t rc=0){error=rc;running=false;clearFrames();freeRows();}
    bool push(const Path& p){
        auto* f=static_cast<Frame*>(api.allocate(sizeof(Frame)));if(!f){finish(user::OutOfMemory);return false;}
        *f={top,p,0};top=f;loaded=false;return true;
    }
    void pop(){auto* f=top;top=f->parent;api.release(f);loaded=false;}
    bool unchanged(){user::FileWatchResult r{};const auto rc=api.watch(revision,mask,r);
        if(rc!=user::Ok||r.changed){finish(rc==user::Ok?uint32_t(Error::conflict):rc);return false;}return true;}
    void advance(){
        ++index;if(index==page.count){top->first=page.next;loaded=false;}else ++top->first;
    }
public:
    uint64_t visited{},matches{},skipped{};
    uint32_t error{};
    bool canceled{};
    explicit Cursor(Backend& backend):api(backend){}
    Cursor(const Cursor&)=delete;Cursor& operator=(const Cursor&)=delete;
    ~Cursor(){clearFrames();freeRows();}
    bool active()const{return running;}
    void cancel(){if(running){canceled=true;finish();}}
    uint32_t start(const Path& scope,const Filter& q){
        finish();visited=matches=skipped=0;canceled=false;filter=q;remaining=0;
        if(q.minimum>q.maximum||(q.from&&q.through&&q.from>q.through)||(!q.files&&!q.folders))return error=user::BadArgument;
        mask=api.drives();if(mask>0x03ffffffu||!mask)return error=user::Unavailable;
        if(scope.drive()){
            const uint32_t bit=1u<<(scope.drive()-'A');if(!(mask&bit))return error=user::BadArgument;
            if(!scope.root()){user::FileDetails f{};const auto rc=api.details(scope,f);
                if(rc!=user::Ok)return error=rc;if(!(f.info.flags&user::Directory))return error=user::BadArgument;}
            mask=bit;
        }else remaining=mask;
        user::FileWatchResult r{};const auto rc=api.watch(0,mask,r);if(rc!=user::Ok)return error=rc;revision=r.revision;
        rows=static_cast<user::FileInfo*>(api.allocate(sizeof(user::FileInfo)*user::MaxEntries));
        capacity=rows?user::MaxEntries:1;if(!rows)rows=&local;
        running=true;if(scope.drive()&&!push(scope))return error;return user::Ok;
    }
    Step step(Result& out){
        if(!running||!unchanged())return Step::Finished;
        if(!top){
            if(!remaining){finish();return Step::Finished;}
            unsigned i=0;while(!(remaining&(1u<<i)))++i;remaining&=~(1u<<i);
            char root[]={char('A'+i),':','\\',0};Path p;
            if(Path::parse(root,p)!=Error::ok||!push(p)){if(running)finish(user::BadArgument);return Step::Finished;}
            return Step::Progress;
        }
        if(top->first==user::Invalid){pop();return Step::Progress;}
        if(!loaded){
            page={};const auto rc=api.list(top->directory,top->first,rows,capacity,page);
            if(!unchanged())return Step::Finished;
            if(rc!=user::Ok){++skipped;pop();return Step::Progress;}
            if(page.count>capacity||(page.next!=user::Invalid&&(!page.count||page.next<=top->first||page.next-top->first!=page.count))){
                finish(user::Invalid);return Step::Finished;}
            if(!page.count){pop();return Step::Progress;}index=0;loaded=true;return Step::Progress;
        }
        const auto& f=rows[index];Path p;
        if(!f.name[0]||f.name[sizeof(f.name)-1]||strchr(f.name,'\\')||strchr(f.name,'/')||!strcmp(f.name,".")||!strcmp(f.name,"..")){
            finish(user::Invalid);return Step::Finished;}
        const bool dir=(f.flags&user::Directory)!=0,eligible=candidate(filter,f);
        const auto join=top->directory.child(f.name,p);++visited;
        advance();
        if(join!=Error::ok){++skipped;return Step::Progress;}
        // A directory is traversed regardless of whether its own name matches.
        if(dir&&!push(p))return Step::Finished;
        if(!eligible)return Step::Progress;
        user::FileDetails meta{};const auto rc=api.details(p,meta);
        if(!unchanged())return Step::Finished;
        if(rc!=user::Ok){++skipped;return Step::Progress;}
        if(!candidate(filter,meta.info)||!modified(filter,meta.modified))return Step::Progress;
        out={p,meta.info.size,meta.info.flags,meta.modified};++matches;return Step::Match;
    }
};
}
