#pragma once
#include "apps/user_api.hpp"
#include "core/clipboard_protocol.hpp"
#include <string.h>

// Diagnostic-only wire client. Production client library is the next stage.
namespace os::clipboard_demo {
using namespace os::user;
using namespace os::clipboard;
constexpr char Text[]=u8"Clipboard: Привіт, світе! 🌍\n";
constexpr char Files[]=u8"C:\\Folder\\Привіт.txt\0D:\\Photos\0";
struct Client {
    uint32_t peer=0,token=0;
    bool opened=false;
    bool connect() {
        if(ipcOpen(Endpoint)!=Denied || ipcOpen()!=Ok)return false;
        opened=true;
        for(unsigned i=0;i<300;++i){
            peer=invoke(Call::ClipboardConnect);
            if(peer && peer<0x80000000u && ipcFind(Endpoint)==peer)
                return invoke(Call::ClipboardConnect)==peer;
            if(peer>=0x80000000u && peer!=Busy)return false;
            if(!sleep(1))return false;
        }
        return false;
    }
    ~Client(){if(opened)ipcClose();}
    uint32_t exchange(Request r,Info& info) {
        const auto t=++token;
        auto rc=ipcSend(peer,RequestType,t,&r,sizeof r);
        if(rc!=Ok)return rc;
        IpcMessage m{};
        rc=ipcReceive(m,300);
        if(rc!=Ok)return rc;
        if(m.sender!=peer || m.type!=ReplyType || m.token!=t || m.bytes!=sizeof(Reply))return Invalid;
        Reply reply{};memcpy(&reply,m.data,sizeof reply);
        if(reply.version!=Protocol)return Invalid;
        info=reply.info;return reply.result;
    }
    uint32_t transfer(Request r,const void* input,void* output,Info& info,bool grant=true,bool keep=false) {
        auto h=sharedCreate(r.bytes);
        if(!h || h>=0x80000000u)return Unavailable;
        SharedView view{};
        uint32_t rc=sharedMap(h,SharedReadWrite,view);
        if(rc==Ok) {
            auto* p=reinterpret_cast<void*>(view.address);
            if(input)memcpy(p,input,r.bytes);
            if(grant)rc=sharedGrant(h,peer,input?SharedRead:SharedReadWrite);
            if(rc==Ok){r.shared=h;rc=exchange(r,info);}
            if(output && rc==Ok)memcpy(output,p,r.bytes);
            // Mutate the transfer after success. Clipboard must own its copy.
            if(input)memset(p,0,r.bytes);
        }
        if(!keep && sharedClose(h)!=Ok)return Unavailable;
        return rc;
    }
};
inline bool writer() {
    Client c;Info i{};
    if(!c.connect() || c.exchange({Protocol,Query},i)!=Ok || i.format!=None)return false;
    // Leave the writer's mapping and SHM object open intentionally. Exit must
    // release them, while the service retains its independent snapshot.
    return c.transfer({Protocol,Set,0,Utf8,Copy,sizeof Text-1},Text,nullptr,i,true,true)==Ok &&
        i.format==Utf8 && i.bytes==sizeof Text-1;
}
inline bool reader() {
    Client c;Info i{};
    if(!c.connect() || c.exchange({Protocol,Query},i)!=Ok ||
       i.format!=Utf8 || i.bytes!=sizeof Text-1)return false;
    auto gen=i.generation;
    char out[sizeof Text]{};
    if(c.transfer({Protocol,Get,gen,0,0,sizeof Text-1},nullptr,out,i)!=Ok || strcmp(out,Text))return false;
    log("CLIP OWNER EXIT SNAPSHOT PASS\r\n");
    const char bad[]={'a',0,'b'};
    if(c.transfer({Protocol,Set,0,Utf8,Copy,sizeof bad},bad,nullptr,i)!=BadArgument || i.generation!=gen ||
       c.transfer({Protocol,Set,0,Utf8,Copy,sizeof Text-1},Text,nullptr,i,false)!=Denied || i.generation!=gen)return false;
    if(c.transfer({Protocol,Set,gen,Paths,Cut,sizeof Files-1,2},Files,nullptr,i)!=Ok ||
       i.format!=Paths || i.items!=2 || i.intent!=Cut || i.generation==gen)return false;
    const auto cutGen=i.generation;
    char paths[sizeof Files]{};
    if(c.exchange({Protocol,Clear,gen},i)!=Stale || i.generation!=cutGen ||
       c.transfer({Protocol,Get,gen,0,0,sizeof Files-1},nullptr,paths,i)!=Stale ||
       c.transfer({Protocol,Get,cutGen,0,0,1},nullptr,paths,i)!=BadArgument ||
       c.transfer({Protocol,Get,cutGen,0,0,sizeof Files-1},nullptr,paths,i)!=Ok ||
       memcmp(paths,Files,sizeof Files-1))return false;
    if(c.exchange({Protocol,Clear,cutGen},i)!=Ok || i.format!=None || i.generation==cutGen)return false;
    // Exercise SHM across many pages and beyond the old 16/64 KiB limits.
    constexpr uint32_t Large=128*1024;
    auto* large=static_cast<char*>(allocate(Large));
    if(!large)return false;
    for(uint32_t n=0;n<Large;++n)large[n]=char('a'+n%26);
    bool ok=c.transfer({Protocol,Set,0,Utf8,Copy,Large},large,nullptr,i)==Ok;
    if(ok){
        memset(large,0,Large);
        ok=c.transfer({Protocol,Get,i.generation,0,0,Large},nullptr,large,i)==Ok;
        for(uint32_t n=0;n<Large && ok;++n)ok=large[n]==char('a'+n%26);
    }
    if(!release(large))ok=false;
    if(!ok || c.exchange({Protocol,Clear,i.generation},i)!=Ok)return false;
    log("CLIP LARGE TRANSFER PASS\r\n");
    return c.exchange({Protocol,Query},i)==Ok && i.format==None && !i.bytes && !i.items;
}
}
