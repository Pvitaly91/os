#pragma once
#include "apps/user_api.hpp"
#include "core/api_error.hpp"
#include "core/format_api.hpp"
#include <string.h>

namespace os::user {
// A borrowed, read-only Source. Every full read is a single transaction
// with a content version. Prefix/range reads never hash the unread tail of
// a potentially enormous file. The drive cursor guards those ranges, as
// well as changes between probe, decode and publication (including remount).
class FormatFile {
    using Status=format::Status;
    Path path{};
    uint32_t mask{},since{};
    FileVersion version{};
    bool versioned{};
    const volatile uint32_t* cancelled{};
    static Status error(uint32_t rc){
        switch(fileError(rc)){
        case Error::busy:case Error::conflict:case Error::tooLong:return Status::Stale;
        case Error::outOfMemory:return Status::NoMemory;
        default:return Status::Io;
        }
    }
    static Status read(void* opaque,uint64_t offset,void* destination,uint32_t bytes){
        auto& f=*static_cast<FormatFile*>(opaque);
        if(offset>f.source.bytes || bytes>f.source.bytes-offset || (!destination && bytes))return Status::Invalid;
        if(!bytes)return Status::Ok;
        const auto before=f.check();if(before!=Status::Ok)return before;
        if(!offset && bytes==f.source.bytes){
            FileVersion v{};uint32_t n=0;
            const ReadVersionRequest request{address(f.path.text()),address(destination),bytes,address(&n),address(&v)};
            const auto rc=invoke(Call::FileReadVersion,address(&request));
            if(rc!=Ok)return error(rc);
            if(n!=bytes || v.size!=bytes || (f.versioned && memcmp(v.digest,f.version.digest,sizeof v.digest)))return Status::Stale;
            f.version=v;f.versioned=true;
            return f.check();
        }
        auto* p=static_cast<uint8_t*>(destination);
        while(bytes){
            const auto part=bytes>MaxTransfer?MaxTransfer:bytes;uint32_t got=0;
            const ReadRequest request{address(f.path.text()),address(p),part,address(&got),uint32_t(offset),uint32_t(offset>>32)};
            const auto rc=invoke(Call::FileRead,address(&request));if(rc!=Ok)return error(rc);
            const auto after=f.check();if(after!=Status::Ok)return after;
            if(got!=part)return Status::Io;
            p+=part;offset+=part;bytes-=part;
        }
        return Status::Ok;
    }
public:
    format::Source source{};
    FormatFile()=default;
    FormatFile(const FormatFile&)=delete;
    FormatFile& operator=(const FormatFile&)=delete;
    Status open(const char* name,const volatile uint32_t* cancel=nullptr){
        source={};versioned=false;cancelled=cancel;
        if(Path::parse(name,path)!=Error::ok || path.root())return Status::Invalid;
        mask=1u<<(path.drive()-'A');
        FileWatchResult w{};
        if(fileWatch(0,mask,w,0)!=Ok)return Status::Io;
        since=w.revision;
        FileInfo f{};const StatRequest stat{address(path.text()),address(&f)};
        const auto rc=invoke(Call::FileStat,address(&stat));if(rc!=Ok)return error(rc);
        if(f.flags&Directory)return Status::Unsupported;
        const auto ready=check();if(ready!=Status::Ok)return ready;
        source={f.size,this,read,path.name(),uint32_t(strlen(path.name()))};
        return Status::Ok;
    }
    Status check()const{
        if(cancelled && *cancelled)return Status::Cancelled;
        FileWatchResult w{};
        if(!mask || fileWatch(since,mask,w,0)!=Ok)return Status::Io;
        return w.changed?Status::Stale:Status::Ok;
    }
};
}
