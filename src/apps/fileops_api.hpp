#pragma once
#include "apps/user_libraries.hpp"
#include "core/fileops_protocol.hpp"
#include "fs/files.hpp"
#include <string.h>

namespace os::fileops {
// Session-wide jobs are identified by service PID + monotonically assigned ID.
// A live client may be retained by a UI without owning the job's lifetime.
struct Handle {uint32_t service,id;};
class Client {
    uint32_t peer{};
    bool owned{};
    inline static uint32_t token{};
    uint32_t send(const Request& r,Status& status){
        using namespace user;
        if(!peer)return NoPeer;
        if(token==0xffffffffu)return Unavailable;
        IpcMessage m{};const auto t=++token;
        const auto rc=ipcCall(peer,RequestType,t,&r,sizeof r,ReplyType,m,
            (r.command==Paste || r.command==PasteKeepBoth || r.command==PasteInteractive || r.command==RecycleGroup || r.command==DeleteGroup || r.command==DropGroup)?3000:300);
        if(rc!=Ok)return rc;
        Reply response{};
        if(m.sender!=peer || m.type!=ReplyType || m.token!=t || m.bytes!=sizeof response)return Invalid;
        memcpy(&response,m.data,sizeof response);if(response.protocol!=Protocol)return Invalid;
        if(response.result==Ok)status=response.status;
        return response.result;
    }
    struct SharedPaths {
        uint32_t handle{}; Paths* data{};
        ~SharedPaths(){if(handle)(void)user::sharedClose(handle);}
        uint32_t create(uint32_t peer,uint32_t rights){
            using namespace user;
            const auto h=sharedCreate(sizeof(Paths));if(!h || h>=0x80000000u)return h?h:Unavailable;
            handle=h;SharedView v{};auto rc=sharedMap(h,SharedReadWrite,v);if(rc!=Ok)return rc;
            if(v.bytes!=sizeof(Paths) || !v.address)return Invalid;data=reinterpret_cast<Paths*>(v.address);
            return sharedGrant(h,peer,rights);
        }
    };
    static bool copyPath(char* out,const char* in){if(!in)return false;unsigned n=0;while(n<user::MaxPath && in[n])++n;
        if(n==user::MaxPath)return false;memcpy(out,in,n+1);return true;}
public:
    Client()=default;Client(const Client&)=delete;Client& operator=(const Client&)=delete;
    ~Client(){if(owned)(void)user::ipcClose();}
    uint32_t open(){
        using namespace user;
        if(peer)return Ok;
        if((invoke(Call::Capabilities)&(Ipc|Shared))!=(Ipc|Shared))return Denied;
        if(!owned){const auto rc=ipcOpen();if(rc!=Ok && rc!=Busy)return rc;owned=rc==Ok;}
        const auto start=ticks();
        do{const auto pid=invoke(Call::FileOpsConnect);
            if(pid && pid<0x80000000u){if(ipcFind(Endpoint)==pid){peer=pid;return Ok;}}
            else if(pid!=Busy)return pid?pid:Unavailable;
            if(!sleep(1))return Interrupted;
        }while(uint32_t(ticks()-start)<300);
        return Timeout;
    }
    uint32_t submit(const char* source,const char* destination,uint32_t flags,Handle& h){
        using namespace user;
        if(!peer)return NoPeer;
        if(flags&~uint32_t(Move|Overwrite|StartPaused))return BadArgument;
        SharedPaths p;auto rc=p.create(peer,SharedRead);if(rc!=Ok)return rc;
        if(!copyPath(p.data->source,source) || !copyPath(p.data->destination,destination))return BadArgument;
        Status s{};rc=send({Protocol,Submit,0,flags,p.handle},s);if(rc==Ok)h={peer,s.id};return rc;
    }
    uint32_t control(Handle h,uint32_t command,Status& s){
        using namespace user;
        if(h.service!=peer || !h.id)return NoPeer;
        if((command<Query || command>Forget || command==List) && command!=KeepBoth && command!=RunNext)return BadArgument;
        return send({Protocol,command,h.id,0,0},s);
    }
    uint32_t mutate(uint32_t command,const char* source,const char* destination,Handle& h){
        using namespace user;
        if(command!=RenameItem && command!=RestoreItem && command!=PurgeItem)return BadArgument;
        SharedPaths p;auto rc=p.create(peer,SharedRead);if(rc!=Ok)return rc;
        if(!copyPath(p.data->source,source) || !copyPath(p.data->destination,destination?destination:""))return BadArgument;
        Status s{};rc=send({Protocol,command,0,0,p.handle},s);if(rc==Ok)h={peer,s.id};return rc;
    }
    uint32_t removeGroup(const char* const* paths,unsigned n,bool permanent,Handle& h){
        using namespace user;
        if(!peer || !paths || !n || n>4096)return BadArgument;
        uint32_t bytes=0;for(unsigned i=0;i<n;++i){if(!paths[i])return BadArgument;unsigned len=0;while(len<MaxPath && paths[i][len])++len;
            if(len==MaxPath || len+1>1048576-bytes)return BadArgument;bytes+=len+1;}
        const auto id=sharedCreate(bytes);if(!id || id>=0x80000000u)return id?id:Unavailable;
        SharedView v{};auto rc=sharedMap(id,SharedReadWrite,v);
        if(rc==Ok){auto* p=reinterpret_cast<char*>(v.address);for(unsigned i=0;i<n;++i){unsigned len=unsigned(strlen(paths[i]))+1;memcpy(p,paths[i],len);p+=len;}
            rc=sharedGrant(id,peer,SharedRead);}
        Status s{};if(rc==Ok)rc=send({Protocol,permanent?DeleteGroup:RecycleGroup,n,bytes,id},s);
        sharedClose(id);if(rc==Ok)h={peer,s.id};return rc;
    }
    uint32_t list(uint32_t after,Status& s,Handle& h){const auto rc=send({Protocol,List,after,0,0},s);if(rc==user::Ok)h={peer,s.id};return rc;}
    uint32_t describe(Handle h,Paths& out){
        using namespace user;
        if(h.service!=peer || !h.id)return NoPeer;
        SharedPaths p;auto rc=p.create(peer,SharedReadWrite);if(rc!=Ok)return rc;
        Status s{};rc=send({Protocol,Describe,h.id,0,p.handle},s);if(rc==Ok)out=*p.data;return rc;
    }
    // Service-owned atomic enqueue: Cut consumption is generation-checked by
    // the service after every job succeeds, even if the initiating UI exits.
    uint32_t paste(const clipboard::Snapshot& snap,const char* directory,Handle& first,uint32_t& count,bool keepBoth=false,bool interactive=false,uint32_t* flags=nullptr){
        using namespace user;
        first={};count=0;
        if(!peer || !snap.service || !clipboard::validInfo(snap.info) || snap.info.format!=clipboard::Paths)return BadArgument;
        SharedPaths p;auto rc=p.create(peer,SharedRead);if(rc!=Ok)return rc;
        p.data->source[0]=0;if(!copyPath(p.data->destination,directory))return BadArgument;
        Status s{};rc=send({Protocol,keepBoth?PasteKeepBoth:interactive?PasteInteractive:Paste,snap.info.generation,snap.service,p.handle},s);
        if(rc==Ok){first={peer,s.id};count=s.reserved;if(flags)*flags=s.flags;}return rc;
    }
    uint32_t drop(const char* packed,uint32_t bytes,uint32_t n,uint32_t effect,uint32_t revision,const char* directory,Handle& h,uint32_t& flags){
        using namespace user;
        if(!peer || !packed || !n || n>clipboard::MaxItems || !bytes || bytes>clipboard::MaxBytes)return BadArgument;
        const uint32_t size=sizeof(DropGroupHeader)+bytes;
        const auto id=sharedCreate(size);if(!id || id>=0x80000000u)return id?id:Unavailable;
        SharedView v{};auto rc=sharedMap(id,SharedReadWrite,v);
        if(rc==Ok){
            auto* p=reinterpret_cast<DropGroupHeader*>(v.address);p->effect=effect;p->revision=revision;
            if(!copyPath(p->directory,directory))rc=BadArgument;
            else {memcpy(p+1,packed,bytes);rc=sharedGrant(id,peer,SharedRead);}
        }
        Status s{};if(rc==Ok)rc=send({Protocol,DropGroup,n,size,id},s);
        sharedClose(id);if(rc==Ok){h={peer,s.id};flags=s.flags;}return rc;
    }
    uint32_t batch(Handle h,Status& s,bool forget=false){
        if(h.service!=peer || !h.id)return user::NoPeer;
        return send({Protocol,forget?BatchForget:BatchQuery,h.id,0,0},s);
    }
    uint32_t history(bool redo,Handle& h){Status s{};const auto rc=send({Protocol,redo?Redo:Undo,0,0,0},s);if(rc==user::Ok)h={peer,s.id};return rc;}
    uint32_t historyInfo(Status& s){return send({Protocol,HistoryQuery,0,0,0},s);}
    uint32_t historyPage(uint32_t offset,uint32_t rows,HistorySnapshot& out){
        using namespace user;
        if(!peer || !rows || rows>HistoryRows)return BadArgument;
        auto h=sharedCreate(sizeof out);if(!h || h>=0x80000000u)return h?h:Unavailable;
        SharedView v{};auto rc=sharedMap(h,SharedReadWrite,v);if(rc==Ok)rc=sharedGrant(h,peer,SharedReadWrite);
        Status s{};if(rc==Ok)rc=send({Protocol,HistoryPage,offset,rows,h},s);
        if(rc==Ok)memcpy(&out,reinterpret_cast<const void*>(v.address),sizeof out);
        sharedClose(h);return rc;
    }
    uint32_t snapshot(uint32_t offset,uint32_t rows,QueueSnapshot& out){
        using namespace user;
        if(!peer || !rows || rows>QueueRows)return BadArgument;
        const auto h=sharedCreate(sizeof out);if(!h || h>=0x80000000u)return h?h:Unavailable;
        SharedView v{};auto rc=sharedMap(h,SharedReadWrite,v);
        if(rc==Ok)rc=sharedGrant(h,peer,SharedReadWrite);
        Status s{};if(rc==Ok)rc=send({Protocol,QueuePage,offset,rows,h},s);
        if(rc==Ok)memcpy(&out,reinterpret_cast<const void*>(v.address),sizeof out);
        sharedClose(h);return rc;
    }
    Handle handle(uint32_t id)const{return {peer,id};}
    uint32_t resolveAll(Handle h,uint32_t choice){
        if(h.service!=peer || !h.id)return user::NoPeer;
        Status s{};return send({Protocol,ResolveAll,h.id,choice,0},s);
    }
    uint32_t queueControl(uint32_t command){
        if(command!=PauseAll && command!=ResumeAll && command!=ClearFinished)return user::BadArgument;
        Status s{};return send({Protocol,command,0,0,0},s);
    }
    // Paste a clipboard snapshot as independent jobs. Return the exact number
    // accepted if a subsequent enqueue fails; never clear the clipboard here.
    uint32_t submitClipboard(clipboard::Api& api,const clipboard::Snapshot& snap,const char* directory,
                             Handle* handles,uint32_t capacity,uint32_t& accepted){
        using namespace user;
        accepted=0;Path dest;
        if(!clipboard::validInfo(snap.info) || snap.info.format!=clipboard::Paths || !handles ||
           snap.info.items>capacity || Path::parse(directory,dest)!=Error::ok)return BadArgument;
        auto* packed=static_cast<char*>(allocate(snap.info.bytes));if(!packed)return OutOfMemory;
        auto rc=api.readPaths(&snap,packed,snap.info.bytes,nullptr);
        uint32_t pos=0;
        while(rc==Ok && accepted<snap.info.items){
            uint32_t end=pos;while(end<snap.info.bytes && packed[end])++end;
            Path src,target;
            if(end==snap.info.bytes || Path::parse(packed+pos,src)!=Error::ok || src.root() ||
               dest.child(src.name(),target)!=Error::ok){rc=BadArgument;break;}
            rc=submit(src.text(),target.text(),snap.info.intent==clipboard::Cut?Move:0,handles[accepted]);
            if(rc==Ok){++accepted;pos=end+1;}
        }
        release(packed);return rc;
    }
};
}
