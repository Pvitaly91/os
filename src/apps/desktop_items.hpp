#pragma once
#include "core/program.hpp"
#include "apps/file_open.hpp"
#include "apps/file_icon_kind.hpp"
#include <string.h>
#ifdef OS_USER_DOCUMENT
#include "apps/user_api.hpp"
#endif

namespace os::app::desktop {
inline constexpr char Folder[]="C:\\Desktop";
inline constexpr char ContextNotice[]="Desktop context menu";
inline constexpr char PropertiesNotice[]="Desktop file properties";
inline constexpr char LinkHeader[]="OSLINK1\n";
using file_open::upper;using file_open::same;
inline bool shortcut(const char* name){const auto n=strlen(name);return n>4 && same(name+n-4,".LNK");}
inline module::Id program(const Path& p){
    const auto id=file_open::installed(p);
    return module::location(id)==module::Folder::APPS?id:module::Id{};
}
inline Action action(module::Id id){return id==module::Id::Manager?Action::Files:(id==module::Id::Editor||id==module::Id::Search)?Action::Edit:id==module::Id::Settings?Action::Settings:Action::Rejected;}
// Read-only target metadata, independent of authorization to launch it.
// Require one canonical absolute path and no appended records.
template<size_t Capacity=PathCapacity+sizeof(LinkHeader)> inline Error readTarget(const Storage& fs,const Path& file,Path& target){
    if(!fs.read || !shortcut(file.name()))return Error::invalid;
    char bytes[Capacity]{};size_t n=0;
    auto rc=fs.read(file,bytes,sizeof bytes,n,0);
    constexpr size_t header=sizeof LinkHeader-1;
    if(rc!=Error::ok)return rc;
    if(n<=header+1 || n>=sizeof bytes || memcmp(bytes,LinkHeader,header) || bytes[n-1]!='\n')return Error::invalid;
    for(size_t i=header;i<n-1;++i)if(!bytes[i] || bytes[i]=='\r' || bytes[i]=='\n')return Error::invalid;
    bytes[n-1]=0;
    rc=Path::parse(bytes+header,target);
    if(rc!=Error::ok || !same(target.text(),bytes+header))return Error::invalid;
    return Error::ok;
}
inline bool launchable(const Path& target){
    return target.drive() && !target.root() && file_open::executable(target.name()) &&
        (action(program(target))!=Action::Rejected || file_open::portable(target));
}
inline Error resolveApplication(const Storage& fs,const Path& file,Path& target,module::Id& id){
    id={};
    if(!fs.stat)return Error::invalid;
    auto rc=readTarget(fs,file,target);if(rc!=Error::ok)return rc;
    if(!launchable(target))return Error::denied;
    Entry e{};rc=fs.stat(target,e);
    if(rc!=Error::ok)return rc;
    if(e.directory)return Error::invalid;
    id=program(target);
    if(id==module::Id{})id=module::Id::External;
    return Error::ok;
}
inline Error resolve(const Storage& fs,const Path& file,module::Id& id){
    Path target;return resolveApplication(fs,file,target,id);
}
inline Error createShortcut(const Storage& fs,const Path& target,const Path& link){
    if(!fs.stat || !fs.create || !launchable(target) || !shortcut(link.name()))return Error::invalid;
    Path parent;if(link.child("..",parent)!=Error::ok || !same(parent.text(),Folder))return Error::denied;
    Entry e{};auto rc=fs.stat(target,e);if(rc!=Error::ok)return rc;if(e.directory)return Error::invalid;
    char bytes[PathCapacity+sizeof LinkHeader]{};const size_t h=sizeof LinkHeader-1,n=strlen(target.text());
    if(h+n+1>=sizeof bytes)return Error::tooLong;
    memcpy(bytes,LinkHeader,h);memcpy(bytes+h,target.text(),n);bytes[h+n]='\n';
    return fs.create(link,bytes,h+n+1);
}
// Shared host/kernel validation. Only the desktop directory or its direct
// children may select a foreground action; no arbitrary session writes.
inline Error openItem(const Storage& fs,Session& s,const Path& path,bool text,Action& result){
    if(!fs.stat)return Error::invalid;
    Path parent;const bool root=same(path.text(),Folder);
    if(!root && (path.child("..",parent)!=Error::ok || !same(parent.text(),Folder)))return Error::denied;
    Entry e{};auto rc=fs.stat(path,e);if(rc!=Error::ok)return rc;
    if(e.directory){s.browser.directory=path;s.browser.cursor=0;s.browser.selected={};result=Action::Files;}
    else if(root)return Error::invalid;
    else if(shortcut(path.name())){
        module::Id id{};Path target;rc=readTarget(fs,path,target);if(rc!=Error::ok)return rc;
        Entry entry{};rc=fs.stat(target,entry);if(rc!=Error::ok)return rc;
        if(entry.directory){s.browser.directory=target;s.browser.cursor=0;s.browser.selected={};result=Action::Files;s.viewOnly=false;return Error::ok;}
        if(shortcut(target.name()))return Error::denied;
        if(!launchable(target)){
            if(file_open::executable(target.name()))return Error::denied;
            s.browser.selected=target;result=Action::Edit;s.viewOnly=false;return Error::ok;
        }
        rc=resolveApplication(fs,path,target,id);if(rc!=Error::ok)return rc;
        if(id==module::Id::External||id==module::Id::Search){
            if(text || !s.mode.width)return Error::denied;
            s.browser.selected=target;result=Action::Edit;
        }else {result=action(id);if(result==Action::Edit)s.browser.selected={};}
    } else {
        s.browser.selected=path;result=Action::Edit;
    }
    s.viewOnly=false;return Error::ok;
}
struct Item {char name[NameCapacity];module::Id id;bool directory,link;icons::FileIcon icon;};
// One bounded page. Do not invoke filesystem operations in a list visitor.
struct Items : TuiList {Item rows[16];Error error;unsigned selectionMask{};bool explicitSelection{};};
inline void scan(const Storage& fs,Items& c,unsigned page){
    c.count=0;Path folder;Path::parse(Folder,folder);
    struct Context {Items* c;unsigned page;} ctx{&c,page};
    c.error=fs.list?fs.list(folder,[](void* ptr,const Entry& e){
        auto& x=*static_cast<Context*>(ptr);auto& c=*x.c;
        if(c.count>=c.top && c.count-c.top<x.page){auto& r=c.rows[c.count-c.top];r={};memcpy(r.name,e.name,strlen(e.name)+1);r.directory=e.directory;r.link=!e.directory && shortcut(e.name);}
        ++c.count;return true;
    },&ctx):Error::invalid;
    const auto old=c.top;
    if(!c.count)c.cursor=c.top=0;
    else{if(c.cursor>=c.count)c.cursor=c.count-1;c.top=(c.cursor/page)*page;}
    if(c.error!=Error::ok)return;
    if(c.top!=old){scan(fs,c,page);return;}
    for(unsigned i=0;i<page && c.top+i<c.count;++i){auto& r=c.rows[i];Path p;if(r.link && folder.child(r.name,p)==Error::ok)resolve(fs,p,r.id);}
}
inline Error itemPath(const char* name,Path& p){Path folder;Path::parse(Folder,folder);return folder.child(name,p);}
constexpr uint32_t OpenResult=0x100u;
inline Error launchItem(const Storage& fs,Session& s,const Path& path,bool text,Action& result){
#ifdef OS_USER_DOCUMENT

    const auto rc=user::invoke(user::Call::SystemOpen,user::address(path.text()));
    if(rc==OpenResult+uint32_t(Action::Files) || rc==OpenResult+uint32_t(Action::Edit) || rc==OpenResult+uint32_t(Action::Settings)){
        result=Action(rc-OpenResult);return Error::ok;
    }
    return rc<=uint32_t(Error::outOfMemory)?Error(rc):Error::denied;
#else
    return openItem(fs,s,path,text,result);
#endif
}
}
