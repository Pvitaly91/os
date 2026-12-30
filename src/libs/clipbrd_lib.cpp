#include "apps/user_api.hpp"
#include "core/clipboard_api.hpp"
#include "fs/files.hpp"
#include <string.h>

namespace {
using namespace os::clipboard;
using namespace os::user;
constexpr uint32_t CallTicks=300;
// Writable image data is private to each process. No token is reused
// during that process lifetime, including after timeouts or reopen.
uint32_t lastToken;
bool validSnapshot(const Snapshot* s){
    return s && s->service && s->service<0x80000000u && validInfo(s->info);
}
struct Connection {
    uint32_t peer=0;
    bool ownsMailbox=false;
    ~Connection(){if(ownsMailbox)(void)ipcClose();}
    uint32_t open(){
        if((invoke(Call::Capabilities)&(Ipc|Shared))!=(Ipc|Shared))return Denied;
        const auto rc=ipcOpen();
        if(rc!=Ok && rc!=Busy)return rc;
        ownsMailbox=rc==Ok;
        const uint32_t start=ticks();
        do {
            const auto pid=invoke(Call::ClipboardConnect);
            if(pid && pid<0x80000000u){
                if(ipcFind(Endpoint)==pid){peer=pid;return Ok;}
            }else if(pid!=Busy)return pid?pid:Unavailable;
            if(!sleep(1))return Interrupted;
        }while(uint32_t(ticks()-start)<CallTicks);
        return Timeout;
    }
    uint32_t exchange(const Request& r,Snapshot* out,uint32_t timeout=CallTicks){
        if(lastToken==0xffffffffu)return Unavailable;
        const auto token=++lastToken;
        IpcMessage m{};
        const auto rc=ipcCall(peer,RpcRequestType,token,&r,sizeof r,ReplyType,m,timeout);
        if(rc!=Ok)return rc;
        if(m.sender!=peer || m.type!=ReplyType || m.token!=token || m.bytes!=sizeof(Reply))return Invalid;
        Reply reply{};memcpy(&reply,m.data,sizeof reply);
        if(reply.version!=Protocol || !validInfo(reply.info))return Invalid;
        if(out)*out={peer,reply.info};
        return reply.result;
    }
};
struct Transfer {
    uint32_t handle=0;
    char* data=nullptr;
    ~Transfer(){if(handle)(void)sharedClose(handle);}
    uint32_t create(uint32_t bytes,uint32_t peer,uint32_t rights){
        if(!bytes || bytes>MaxBytes)return BadArgument;
        const auto h=sharedCreate(bytes);
        if(!h || h>=0x80000000u)return h?h:Unavailable;
        handle=h;
        SharedView view{};
        auto rc=sharedMap(h,SharedReadWrite,view);
        if(rc!=Ok)return rc;
        if(view.bytes!=bytes || !view.address)return Invalid;
        data=reinterpret_cast<char*>(view.address);
        return sharedGrant(h,peer,rights);
    }
};
uint32_t query(Snapshot* out){
    if(!out)return BadArgument;
    Connection c;const auto rc=c.open();
    return rc==Ok?c.exchange({Protocol,Query},out):rc;
}
uint32_t checkPeer(Connection& c,const Snapshot* expected,Snapshot* out){
    const auto rc=c.open();
    if(rc!=Ok)return rc;
    if(expected && expected->service!=c.peer){
        const auto q=c.exchange({Protocol,Query},out);
        return q==Ok?Stale:q;
    }
    return Ok;
}
uint32_t setData(uint32_t format,const void* data,uint32_t bytes,const Snapshot* expected,Snapshot* out){
    if(!dataFormat(format)||!data || !bytes || bytes>MaxBytes || (expected && !validSnapshot(expected)))return BadArgument;
    const uint32_t generation=expected?expected->info.generation:0;
    Connection c;auto rc=checkPeer(c,expected,out);
    if(rc!=Ok)return rc;
    Transfer t;rc=t.create(bytes,c.peer,SharedRead);
    if(rc!=Ok)return rc;
    memcpy(t.data,data,bytes);
    return c.exchange({Protocol,Set,generation,format,Copy,bytes,0,t.handle},out);
}
uint32_t setText(const char* text,uint32_t bytes,const Snapshot* expected,Snapshot* out){return setData(Utf8,text,bytes,expected,out);}
bool canonical(const char* text,os::Path& path){
    if(!text)return false;
    unsigned length=0;while(length<os::PathCapacity && text[length])++length;
    return length<os::PathCapacity && os::Path::parse(text,path)==os::Error::ok && !path.root();
}
uint32_t setPaths(const char* const* paths,uint32_t count,uint32_t intent,const Snapshot* expected,Snapshot* out){
    if(!paths || !count || count>MaxItems || (intent!=Copy && intent!=Cut) ||
       (expected && !validSnapshot(expected)))return BadArgument;
    uint32_t bytes=0;
    for(uint32_t i=0;i<count;++i){
        os::Path path;if(!canonical(paths[i],path))return BadArgument;
        const auto n=uint32_t(strlen(path.text())+1);
        if(n>MaxBytes-bytes)return BadArgument;
        bytes+=n;
    }
    const uint32_t generation=expected?expected->info.generation:0;
    Connection c;auto rc=checkPeer(c,expected,out);
    if(rc!=Ok)return rc;
    Transfer t;rc=t.create(bytes,c.peer,SharedRead);
    if(rc!=Ok)return rc;
    uint32_t offset=0;
    for(uint32_t i=0;i<count;++i){
        os::Path path;if(!canonical(paths[i],path))return BadArgument;
        const auto n=uint32_t(strlen(path.text())+1);
        if(n>bytes-offset)return BadArgument;
        memcpy(t.data+offset,path.text(),n);offset+=n;
    }
    if(offset!=bytes)return BadArgument;
    return c.exchange({Protocol,Set,generation,Paths,intent,bytes,count,t.handle},out);
}
uint32_t read(const Snapshot* expected,char* buffer,uint32_t capacity,Snapshot* out,uint32_t format,bool terminate=false){
    if(!validSnapshot(expected) || !buffer)return BadArgument;
    const Snapshot saved=*expected;
    if(saved.info.format==None)return Empty;
    if(saved.info.format!=format)return BadArgument;
    const auto bytes=saved.info.bytes;
    if(capacity<bytes+(terminate?1u:0u))return BufferTooSmall;
    Connection c;auto rc=checkPeer(c,&saved,out);
    if(rc!=Ok)return rc;
    Transfer t;rc=t.create(bytes,c.peer,SharedReadWrite);
    if(rc!=Ok)return rc;
    Snapshot actual{};
    rc=c.exchange({Protocol,Get,saved.info.generation,0,0,bytes,0,t.handle},&actual);
    if(actual.service && out)*out=actual;
    if(rc!=Ok)return rc;
    if(actual.info.generation!=saved.info.generation || actual.info.format!=format ||
       actual.info.bytes!=bytes || actual.info.items!=saved.info.items ||
       actual.info.intent!=saved.info.intent)return Invalid;
    memcpy(buffer,t.data,bytes);
    if(terminate)buffer[bytes]=0;
    return Ok;
}
uint32_t readText(const Snapshot* expected,char* buffer,uint32_t capacity,Snapshot* out){
    return read(expected,buffer,capacity,out,Utf8,true);
}
uint32_t readPaths(const Snapshot* expected,char* buffer,uint32_t capacity,Snapshot* out){
    return read(expected,buffer,capacity,out,Paths);
}
uint32_t readData(const Snapshot* expected,void* buffer,uint32_t capacity,Snapshot* out){
    if(!validSnapshot(expected)||!dataFormat(expected->info.format))return BadArgument;
    return read(expected,static_cast<char*>(buffer),capacity,out,expected->info.format);
}
uint32_t historyList(HistoryCatalog* catalog,Snapshot* current){
    if(!catalog||!current)return BadArgument;Connection c;auto rc=c.open();if(rc!=Ok)return rc;
    Transfer t;rc=t.create(sizeof(HistoryCatalog),c.peer,SharedReadWrite);if(rc!=Ok)return rc;
    rc=c.exchange({Protocol,HistoryList,0,0,0,sizeof(HistoryCatalog),0,t.handle},current);if(rc!=Ok)return rc;
    HistoryCatalog result{};memcpy(&result,t.data,sizeof result);if(result.count>HistoryLimit)return Invalid;
    for(unsigned i=0;i<result.count;++i){const auto& r=result.rows[i];if(!validInfo(r.info)||r.info.intent!=Copy||r.info.generation>=current->info.generation||r.preview[sizeof r.preview-1])return Invalid;}
    *catalog=result;return Ok;
}
uint32_t historyRestore(const Snapshot* expected,uint32_t id,Snapshot* out){
    if(!validSnapshot(expected)||!id)return BadArgument;Connection c;auto rc=checkPeer(c,expected,out);
    return rc==Ok?c.exchange({Protocol,HistoryRestore,expected->info.generation,0,0,0,id},out):rc;
}
uint32_t historyClear(const Snapshot* expected,Snapshot* out){
    if(!validSnapshot(expected))return BadArgument;Connection c;auto rc=checkPeer(c,expected,out);
    return rc==Ok?c.exchange({Protocol,HistoryClear,expected->info.generation},out):rc;
}
uint32_t clear(const Snapshot* expected,Snapshot* out){
    if(expected && !validSnapshot(expected))return BadArgument;
    const auto generation=expected?expected->info.generation:0;
    Connection c;const auto rc=checkPeer(c,expected,out);
    return rc==Ok?c.exchange({Protocol,Clear,generation},out):rc;
}
uint32_t waitChange(const Snapshot* expected,uint32_t timeout,Snapshot* out){
    if(!validSnapshot(expected) || !out || timeout>MaxWaitTicks)return BadArgument;
    const Snapshot saved=*expected;
    Connection c;auto rc=c.open();if(rc!=Ok)return rc;
    if(!timeout || c.peer!=saved.service){
        rc=c.exchange({Protocol,Query},out);
        return rc==Ok && out->service==saved.service && out->info.generation==saved.info.generation?Timeout:rc;
    }
    // Service owns the deadline; transport has additional bounded time
    // for dispatch and delivery. No busy polling of clipboard generations.
    return c.exchange({Protocol,WaitChange,saved.info.generation,0,0,timeout},out,timeout+CallTicks);
}
}
extern "C" int clipbrd_main(os::clipboard::Api* out){
    using namespace os::clipboard;
    if(!out)return 0;
    const bool legacy=out->abi==1&&out->bytes==LegacyApiBytes;
    if(!legacy&&(out->abi!=LibraryAbi||out->bytes!=sizeof(Api)))return 0;
    const Api api{legacy?1u:LibraryAbi,legacy?LegacyApiBytes:uint32_t(sizeof(Api)),query,setText,setPaths,readText,readPaths,clear,waitChange,setData,readData,historyList,historyRestore,historyClear};
    memcpy(out,&api,api.bytes);
    return 1;
}
