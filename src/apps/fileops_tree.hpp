#pragma once
#include "apps/user_api.hpp"
#include "apps/file_open.hpp"
#include "fs/files.hpp"
#include <string.h>
#include <stddef.h>

namespace os::fileops::tree {
using namespace os::user;
#ifdef OS_FILEOPS_GUARD
uint32_t guardedWrite(Call op,uint32_t arg);
#else
inline uint32_t guardedWrite(Call op,uint32_t arg){return invoke(op,arg);}
#endif
inline uint32_t stat(const Path& p,FileInfo& info){const StatRequest r{address(p.text()),address(&info)};return invoke(Call::FileStat,address(&r));}
inline uint32_t pathCall(Call op,const Path& p){return guardedWrite(op,address(p.text()));}
inline constexpr uint32_t missing=uint32_t(Error::notFound);
inline bool protectedEntry(const Path& p,const FileInfo& e){
    return app::systemPath(p) || (e.flags&(ReadOnly|Hidden|System)) || app::file_open::same(p.text(),"C:\\Desktop");
}
inline bool scratch(const char* s){
    if(strlen(s)!=12 || app::file_open::upper(s[0])!='F' || app::file_open::upper(s[1])!='O' || !app::file_open::same(s+8,".TMP"))return false;
    for(unsigned i=2;i<8;++i)if(!strchr("0123456789ABCDEFabcdef",s[i]))return false;
    return true;
}
// Resolve every existing component to its actual on-disk spelling. In
// particular a FAT short alias cannot bypass the descendant/system checks.
inline uint32_t canonical(const Path& in,Path& out,bool allowMissingLeaf,FileInfo* leaf=nullptr){
    if(!in.drive())return BadArgument;
    char root[]={in.drive(),':','\\',0};Path current;
    if(Path::parse(root,current)!=Error::ok)return BadArgument;
    const char* p=in.text()+3;
    if(!*p){out=current;if(leaf)return stat(out,*leaf);return Ok;}
    while(*p){
        unsigned n=0;while(p[n] && p[n]!='\\')++n;
        if(!n || n>=MaxName)return BadArgument;
        char part[MaxName];memcpy(part,p,n);part[n]=0;
        Path requested;if(current.child(part,requested)!=Error::ok)return BadArgument;
        const bool last=!p[n];FileInfo f{};auto rc=stat(requested,f);
        if(last && allowMissingLeaf && rc==missing){out=requested;if(leaf)*leaf={};return Ok;}
        if(rc!=Ok)return rc;
        if(!last && !(f.flags&Directory))return BadArgument;
        if(!f.name[0] || current.child(f.name,requested)!=Error::ok)return BadArgument;
        current=requested;
        if(last){out=current;if(leaf)*leaf=f;return Ok;}
        p+=n+1;
    }
    return BadArgument;
}
inline bool contains(const Path& parent,const Path& child){
    const char* a=parent.text();const char* b=child.text();
    while(*a){if(!*b || app::file_open::upper(*a++)!=app::file_open::upper(*b++))return false;}
    return !*b || parent.root() || *b=='\\';
}
inline bool overlap(const Path& a,const Path& b){return contains(a,b)||contains(b,a);}
// Memory-proportional breadth-first plan. No recursive C++ stack or per-file
// page allocation. Parent links reconstruct canonical paths on demand.
struct Node {
    Node* parent;Node* next;Node* prev;
    uint64_t size;
    uint32_t flags,length;
    char* name(){return reinterpret_cast<char*>(this+1);}
    const char* name()const{return reinterpret_cast<const char*>(this+1);}
};
struct Block {Block* next;uint32_t used;alignas(8) uint8_t data[4080];};
static_assert(sizeof(Block)<=4096,"plan block");
struct Plan {
    Block* blocks{};
    Node* first{};Node* last{};Node* scan{};Node* work{};Node* cleanup{};
    uint32_t index{},revision{};
    uint64_t total{},finished{};
    bool scanned{},removing{};
    Node* add(Node* parent,const char* name,uint32_t flags,uint64_t size){
        const unsigned length=unsigned(strlen(name)),bytes=(sizeof(Node)+length+1+7)&~7u;
        if(bytes>sizeof(Block::data))return nullptr;
        if(!blocks || bytes>sizeof(Block::data)-blocks->used){
            auto* b=static_cast<Block*>(allocate(sizeof(Block)));if(!b)return nullptr;b->next=blocks;b->used=0;blocks=b;
        }
        auto* n=reinterpret_cast<Node*>(blocks->data+blocks->used);blocks->used+=bytes;
        n->parent=parent;n->prev=last;n->next=nullptr;n->size=size;n->flags=flags;n->length=length;
        memcpy(n->name(),name,length+1);
        if(last)last->next=n;else first=n;last=n;return n;
    }
    void clear(){while(blocks){auto* b=blocks;blocks=b->next;release(b);}first=last=scan=work=cleanup=nullptr;}
};
inline bool path(const Path& root,const Node* n,Path& out){
    char text[PathCapacity];const unsigned base=unsigned(strlen(root.text()));unsigned end=base;
    for(auto* p=n;p && p->parent;p=p->parent){
        if(p->length+1>=PathCapacity-end)return false;end+=p->length+1;
    }
    text[end]=0;unsigned i=end;
    for(auto* p=n;p && p->parent;p=p->parent){
        i-=p->length;memcpy(text+i,p->name(),p->length);text[--i]='\\';
    }
    memcpy(text,root.text(),base);
    return Path::parse(text,out)==Error::ok;
}
inline uint32_t driveRevision(char drive,uint32_t since,FileWatchResult& r){
    return fileWatch(since,1u<<(drive-'A'),r,0);
}
// One directory-list page per scheduling quantum. A change on the source
// drive during pagination invalidates the scan rather than mixing indices.
inline uint32_t scanPage(Plan& plan,const Path& source,const Path& dest,bool move){
    if(!plan.scan)return BadArgument;
    Path dir;if(!path(source,plan.scan,dir))return uint32_t(Error::tooLong);
    FileWatchResult revision{};auto rc=driveRevision(source.drive(),plan.index?plan.revision:0,revision);if(rc!=Ok)return rc;
    if(plan.index && revision.changed)return uint32_t(Error::conflict);
    if(!plan.index)plan.revision=revision.revision;
    FileInfo rows[MaxEntries];ListResult result{};
    const ListRequest r{address(dir.text()),plan.index,address(rows),MaxEntries,address(&result)};
    rc=invoke(Call::FileList,address(&r));if(rc!=Ok)return rc;
    rc=driveRevision(source.drive(),plan.revision,revision);if(rc!=Ok)return rc;if(revision.changed)return uint32_t(Error::conflict);
    for(unsigned i=0;i<result.count;++i){
        const auto& f=rows[i];
        if(!f.name[0] || strchr(f.name,'\\') || strchr(f.name,'/') || !strcmp(f.name,".") || !strcmp(f.name,"..") || scratch(f.name))return uint32_t(Error::busy);
        auto* n=plan.add(plan.scan,f.name,f.flags,f.size);if(!n)return OutOfMemory;
        Path a,b;if(!path(source,n,a) || !path(dest,n,b))return uint32_t(Error::tooLong);
        if(app::systemPath(b) || (move && protectedEntry(a,f)))return Denied;
        if(!(f.flags&Directory)){if(f.size>~uint64_t(0)-plan.total)return BadArgument;plan.total+=f.size;}
    }
    if(result.next!=Invalid){if(!result.count || result.next<=plan.index)return Invalid;plan.index=result.next;return Ok;}
    plan.index=0;do{plan.scan=plan.scan->next;}while(plan.scan && !(plan.scan->flags&Directory));
    if(!plan.scan){plan.scanned=true;plan.work=plan.first;plan.cleanup=plan.last;}
    return Ok;
}
}
