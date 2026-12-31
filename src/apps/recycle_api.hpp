#pragma once
#include "apps/fileops_tree.hpp"

namespace os::recycle {
using namespace user;
constexpr char Endpoint[]="os.recycleui",Notice[]="Open recycle bin";
constexpr char Magic[]="OSR1";
inline bool root(char drive,Path& p){char s[]="X:\\Recycle";s[0]=drive;return Path::parse(s,p)==Error::ok;}
inline bool slotName(const char* s){
    if(strlen(s)!=8 || app::file_open::upper(s[0])!='R')return false;
    for(unsigned i=1;i<8;++i)if(!strchr("0123456789ABCDEFabcdef",s[i]))return false;
    return true;
}
inline uint32_t read(const Path& p,void* data,unsigned bytes,uint32_t& got){
    const ReadRequest r{address(p.text()),address(data),bytes,address(&got),0,0};
    return invoke(Call::FileRead,address(&r));
}
inline uint32_t create(const Path& p,const void* data,unsigned bytes){
    const WriteRequest r{address(p.text()),address(data),bytes,0};
    return fileops::tree::guardedWrite(Call::FileCreate,address(&r));
}
inline uint32_t verifyStore(const Path& base){
    Path marker;if(base.child("STORE.ID",marker)!=Error::ok)return BadArgument;
    char data[sizeof Magic+1]{};uint32_t got=0;auto rc=read(marker,data,sizeof data,got);
    return rc==Ok && got==sizeof Magic && !memcmp(data,Magic,sizeof Magic)?Ok:rc==Ok?Invalid:rc;
}
inline uint32_t ensureStore(char drive,Path& base){
    if(!root(drive,base))return BadArgument;
    FileInfo f{};auto rc=fileops::tree::stat(base,f);
    if(rc==fileops::tree::missing){
        rc=fileops::tree::pathCall(Call::FileMkdir,base);if(rc!=Ok)return rc;
        Path marker;base.child("STORE.ID",marker);return create(marker,Magic,sizeof Magic);
    }
    if(rc!=Ok)return rc;if(!(f.flags&Directory))return Denied;
    return verifyStore(base);
}
inline uint32_t entry(const Path& slot,Path& payload,Path& origin){
    Path base,parent,metadata;
    if(!root(slot.drive(),base) || !slotName(slot.name()) || slot.child("..",parent)!=Error::ok ||
       !app::file_open::same(parent.text(),base.text()) || slot.child("ITEM",payload)!=Error::ok ||
       slot.child("ORIGIN.TXT",metadata)!=Error::ok)return BadArgument;
    auto rc=verifyStore(base);if(rc!=Ok)return rc;
    char raw[MaxPath]{};uint32_t got=0;rc=read(metadata,raw,sizeof raw,got);
    if(rc!=Ok)return rc;
    if(got<4 || got>=sizeof raw || raw[got-1]!=0 || strlen(raw)!=got-1 || Path::parse(raw,origin)!=Error::ok ||
       origin.root() || origin.drive()!=slot.drive() || app::systemPath(origin) || app::recyclePath(origin) ||
       app::file_open::same(origin.text(),"C:\\Desktop"))return Invalid;
    FileInfo f{};return fileops::tree::stat(payload,f);
}
// Pick a free name. The kernel creates the directory exclusively together
// with the origin and payload mutation; this lookup reserves no disk state.
inline uint32_t reserve(char drive,Path& slot,Path& payload,Path& metadata,uint32_t start){
    Path base;auto rc=ensureStore(drive,base);if(rc!=Ok)return rc;
    const char hex[]="0123456789ABCDEF";
    for(unsigned i=0;i<1024;++i){uint32_t n=(start+i)&0x0fffffffu;char name[]="R0000000";
        for(unsigned j=0;j<7;++j){name[7-j]=hex[n&15];n>>=4;}
        if(base.child(name,slot)!=Error::ok)return BadArgument;
        FileInfo existing{};rc=fileops::tree::stat(slot,existing);
        if(rc==Ok)continue;
        if(rc!=fileops::tree::missing)return rc;
        if(slot.child("ITEM",payload)!=Error::ok || slot.child("ORIGIN.TXT",metadata)!=Error::ok)return BadArgument;
        return Ok;
    }
    return Busy;
}
inline void cleanup(const Path& slot){
    // Payload must already be absent. Never discard a recovery record first.
    Path payload,metadata;FileInfo f{};
    if(slot.child("ITEM",payload)!=Error::ok || fileops::tree::stat(payload,f)!=fileops::tree::missing ||
       slot.child("ORIGIN.TXT",metadata)!=Error::ok)return;
    fileops::tree::pathCall(Call::FileRemove,metadata);
    fileops::tree::pathCall(Call::FileRemove,slot);
}
}
