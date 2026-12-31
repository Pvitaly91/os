#pragma once
#include "core/preview_protocol.hpp"
#ifndef OS_PREVIEW_HOST
#include "apps/user_api.hpp"
namespace os::preview {
inline Block* mapped(const user::SharedView& v){return reinterpret_cast<Block*>(v.address);}
}
#endif

namespace os::preview {
// One Files process per window. No synchronous RPC and no receive on Files'
// mailbox: clipboard and transfer replies stay with their own consumers.
class Client {
    using Status=format::Status;
    enum class Phase {Off,Delay,Waiting,Ready};
    Phase phase=Phase::Off;
    Path selected{};
    Request request{};
    Block* block{};
    uint32_t peer{},start{},lastTry{},retries{};
    bool cursor{},attempted{};
    Status state=Status::Cancelled;
    void drop(){
        if(block)block->cancelled=1;
        if(request.handle)(void)user::sharedClose(request.handle);
        // Closing revokes future mappings. A running decoder keeps only its
        // own now-retired mapping until unmap, task exit, or fault teardown.
        request.handle=0;peer=0;block=nullptr;
    }
    bool finish(Status code){
        drop();state=code;phase=Phase::Ready;return true;
    }
    bool restart(uint32_t now){
        drop();start=now;cursor=attempted=false;
        state=Status::Stale;phase=Phase::Delay;
        if(!++request.serial)++request.serial;
        return true;
    }
    bool retry(uint32_t now){
        if(++retries>2)return finish(Status::Stale);
        return restart(now);
    }
    bool submit(uint32_t now){
        using namespace user;
        // The first connect may only start the service. Come back on the
        // next UI timer event once the endpoint is open.
        attempted=true;lastTry=now;
        const auto pid=invoke(Call::PreviewConnect);
        if(pid==Busy)return false;
        if(pid==OutOfMemory || pid==TaskLimit)return finish(Status::NoMemory);
        if(!pid || pid>=0x80000000u)return finish(Status::Missing);
        if(ipcFind(Endpoint)!=pid)return false;
        peer=pid;
        const auto h=sharedCreate(sizeof(Block));
        if(!h || h>=0x80000000u)return finish(Status::NoMemory);
        request.handle=h;
        SharedView v{};
        if(sharedMap(h,SharedReadWrite,v)!=Ok || !v.address || v.bytes!=sizeof(Block) ||
            v.rights!=SharedReadWrite)return finish(Status::NoMemory);
        block=mapped(v);
        block->done=0;block->cancelled=0;
        memcpy(block->path,selected.text(),strlen(selected.text())+1);
        auto rc=sharedGrant(h,peer,SharedReadWrite);
        if(rc==Ok){
            const auto mailbox=ipcOpen();
            if(mailbox!=Ok && mailbox!=Busy)return finish(Status::Missing);
            rc=ipcSend(peer,RequestType,request.serial,&request,sizeof request);
            if(mailbox==Ok)(void)ipcClose();
        }
        if(rc==QueueFull || rc==Busy || rc==NoPeer){drop();return false;}
        if(rc!=Ok)return finish(Status::Missing);
        phase=Phase::Waiting;
        return false;
    }
public:
    Client()=default;
    Client(const Client&)=delete;
    Client& operator=(const Client&)=delete;
    ~Client(){shutdown();}
    bool pending()const{return phase==Phase::Delay || phase==Phase::Waiting;}
    Status status()const{return state;}
    const Result* result()const{return phase==Phase::Ready && block?&block->result:nullptr;}
    bool matches(const Path& path)const{return phase!=Phase::Off && !strcmp(path.text(),selected.text());}
    bool cancel(){
        if(phase==Phase::Off)return false;
        drop();phase=Phase::Off;state=Status::Cancelled;
        return true;
    }
    void shutdown(){cancel();}
    bool select(const Path& path){
        if(!path.drive() || path.root())return cancel();
        if(matches(path))return false;
        selected=path;retries=0;
        request.protocol=Protocol;
        if(!request.session)request.session=user::current();
        request.mask=1u<<(path.drive()-'A');
        return restart(user::ticks());
    }
    bool tick(){
        using namespace user;
        if(phase==Phase::Off)return false;
        const auto now=ticks();
        FileWatchResult w{};
        if(fileWatch(cursor?request.revision:0,request.mask,w,0)!=Ok){
            if(phase==Phase::Ready && state==Status::Io)return false;
            return finish(Status::Io);
        }
        if(cursor && w.changed){retries=0;return restart(now);}
        if(!cursor){request.revision=w.revision;cursor=true;}
        if(phase==Phase::Ready)return false;
        if(uint32_t(now-start)>=TimeoutTicks){log("PREVIEW TIMEOUT\r\n");return finish(Status::Cancelled);}
        if(phase==Phase::Delay){
            if(uint32_t(now-start)<DebounceTicks || (attempted && uint32_t(now-lastTry)<4))return false;
            return submit(now);
        }
        if(!block->done){
            if(ipcFind(Endpoint)!=peer)return finish(Status::Missing);
            return false;
        }
        // Busy means the publisher has set done but has not unmapped yet.
        // NoPeer means task teardown already removed the grant and mapping.
        const auto rc=sharedGrant(request.handle,peer,0);
        if(rc==Busy)return false;
        if((rc!=Ok && rc!=NoPeer) || !preview::matches(request,*block) ||
           !validResult(block->result,block->status))return finish(Status::Invalid);
        if(fileWatch(request.revision,request.mask,w,0)!=Ok)return finish(Status::Io);
        if(w.changed || block->status==Status::Stale)return retry(now);
        state=block->status;phase=Phase::Ready;
        if(state!=Status::Ok && !block->result.info.id)drop();
        return true;
    }
};
}
