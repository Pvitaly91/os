#pragma once
#include "core/task_api.hpp"
#include "core/user_calls.hpp"
#include <string.h>

namespace os::ipc {
using namespace user;
// Kernel-only FIFO. Window channels use the same transport with typed
// payloads and no user-accessible sender endpoint.
template<class Message,unsigned Depth> struct Queue {
    unsigned head{},count{};
    Message messages[Depth]{};
    Message* last() { return count?&messages[(head+count-1)%Depth]:nullptr; }
    uint32_t push(const Message& m) {
        if (count==Depth) return QueueFull;
        messages[(head+count++)%Depth]=m;
        return Ok;
    }
    uint32_t pop(Message& out) {
        if (!count) return Empty;
        out=messages[head]; messages[head]={};
        head=(head+1)%Depth; --count;
        return Ok;
    }
};
// Registry identity (owner/name) and mailbox content have separate locking
// obligations. The runtime pins each endpoint with its slot lock while
// operating on its FIFO or reservation; host callers can use Table directly.
class Table {
public:
    static constexpr unsigned Slots=app::MaxTasks;
    struct Box : Queue<IpcMessage,IpcDepth> {
        uint32_t owner;
        char name[IpcNameBytes];
        uint32_t rpcPeer,rpcType,rpcToken;
        bool rpcDisconnected;
        IpcMessage rpcReply;
        void cancelRpc(){rpcPeer=rpcType=rpcToken=0;rpcDisconnected=false;rpcReply={};}
        bool pending() const {
            return rpcPeer?(rpcReply.sender||rpcDisconnected):count!=0;
        }
        void peerClosed(uint32_t peer){if(rpcPeer==peer)rpcDisconnected=true;}
        uint32_t enqueue(uint32_t from,uint32_t type,uint32_t token,const void* data,uint32_t size){
            if(size>IpcPayload||(size&&!data))return BadArgument;
            IpcMessage m{from,type,token,size};
            if(size)memcpy(m.data,data,size);
            return push(m);
        }
        uint32_t begin(Box& destination,const IpcCallRequest& r,const void* data){
            if(rpcPeer)return Busy;
            rpcPeer=r.destination;rpcType=r.replyType;rpcToken=r.token;
            rpcDisconnected=false;rpcReply={};
            const auto rc=destination.enqueue(owner,r.type,r.token,data,r.bytes);
            if(rc!=Ok)cancelRpc();
            return rc;
        }
        uint32_t replyFrom(uint32_t from,uint32_t type,uint32_t token,const void* data,uint32_t bytes){
            if(bytes>IpcPayload||(bytes&&!data))return BadArgument;
            if(!rpcPeer||rpcDisconnected)return NoPeer;
            if(rpcPeer!=from||rpcType!=type||rpcToken!=token)return Denied;
            if(rpcReply.sender)return Busy;
            rpcReply={from,type,token,bytes};
            if(bytes)memcpy(rpcReply.data,data,bytes);
            return Ok;
        }
        uint32_t result(IpcMessage& out){
            if(!rpcPeer)return NoPeer;
            if(rpcReply.sender){out=rpcReply;cancelRpc();return Ok;}
            if(rpcDisconnected){cancelRpc();return NoPeer;}
            return Empty;
        }
    };
private:
    Box boxes[Slots]{};
public:
    Box* box(uint32_t id) {
        for(auto& b:boxes)if(id&&b.owner==id)return &b;
        return nullptr;
    }
    const Box* box(uint32_t id) const {
        for(const auto& b:boxes)if(id&&b.owner==id)return &b;
        return nullptr;
    }
    Box* at(unsigned slot){return slot<Slots&&boxes[slot].owner?&boxes[slot]:nullptr;}
    unsigned slot(const Box& b) const{return unsigned(&b-boxes);}
    static bool validName(const char* name) {
        if(!name||!name[0])return false;
        for(unsigned i=0;i<IpcNameBytes;++i){
            const char c=name[i];
            if(!c)return true;
            if(!(c>='a'&&c<='z')&&!(c>='A'&&c<='Z')&&!(c>='0'&&c<='9')&&
                c!='.'&&c!='_'&&c!='-')return false;
        }
        return false;
    }
    uint32_t find(const char* name) const {
        if(!validName(name))return BadArgument;
        for(const auto& b:boxes)if(b.owner&&!strcmp(name,b.name))return b.owner;
        return NoPeer;
    }
    uint32_t open(uint32_t id,const char* name) {
        if(!id||id>=0x80000000u||(name&&!validName(name)))return BadArgument;
        if(box(id))return Busy;
        if(name&&find(name)!=NoPeer)return NameInUse;
        for(auto& b:boxes)if(!b.owner){
            b={};b.owner=id;
            if(name)memcpy(b.name,name,strlen(name)+1);
            return Ok;
        }
        return Busy;
    }
    bool exists(uint32_t id) const{return box(id)!=nullptr;}
    bool rpcActive(uint32_t id) const{const auto* b=box(id);return b&&b->rpcPeer;}
    bool pending(uint32_t id) const{const auto* b=box(id);return b&&b->pending();}
    // Runtime close performs these same mutations under individual locks.
    uint32_t close(uint32_t id){
        auto* b=box(id);if(!b)return NoPeer;
        *b={};
        for(auto& other:boxes)if(other.owner)other.peerClosed(id);
        return Ok;
    }
    uint32_t send(uint32_t from,uint32_t to,uint32_t type,uint32_t token,const void* data,uint32_t size){
        if(size>IpcPayload||(size&&!data))return BadArgument;
        auto* b=box(to);if(!box(from)||!b)return NoPeer;
        return b->enqueue(from,type,token,data,size);
    }
    uint32_t receive(uint32_t id,IpcMessage& out){
        auto* b=box(id);return b?b->pop(out):NoPeer;
    }
    static bool validCall(uint32_t from,const IpcCallRequest& r){
        return r.destination&&r.destination!=from&&r.token&&r.replyType;
    }
    uint32_t beginCall(uint32_t from,const IpcCallRequest& r,const void* data){
        if(!validCall(from,r))return BadArgument;
        auto* b=box(from);auto* dest=box(r.destination);
        return b&&dest?b->begin(*dest,r,data):NoPeer;
    }
    uint32_t reply(uint32_t from,uint32_t to,uint32_t type,uint32_t token,const void* data,uint32_t bytes){
        if(bytes>IpcPayload||(bytes&&!data))return BadArgument;
        auto* b=box(to);return box(from)&&b?b->replyFrom(from,type,token,data,bytes):NoPeer;
    }
    uint32_t callResult(uint32_t id,IpcMessage& out){auto* b=box(id);return b?b->result(out):NoPeer;}
    void cancelCall(uint32_t id){if(auto* b=box(id))b->cancelRpc();}
    unsigned size() const{
        unsigned n=0;for(const auto& b:boxes)if(b.owner)++n;return n;
    }
    unsigned queued() const{
        unsigned n=0;for(const auto& b:boxes)n+=b.count+(b.rpcReply.sender?1u:0u);return n;
    }
};
static_assert(sizeof(Table)<=65536,"bounded IPC state");
}
