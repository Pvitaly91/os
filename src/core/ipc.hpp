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
// A small, bounded mailbox table, shared only inside the kernel. The x86
// runtime allocates the bounded table on first use and frees it when the last box closes.
// Serialized by the single-CPU scheduler; never accessed from a user mapping.
class Table {
    struct Box : Queue<IpcMessage,IpcDepth> {
        uint32_t owner;
        char name[IpcNameBytes];
        // Reserved response storage does not consume normal FIFO capacity.
        uint32_t rpcPeer,rpcType,rpcToken;
        IpcMessage rpcReply;
        void cancelRpc(){rpcPeer=rpcType=rpcToken=0;rpcReply={};}
    };
    Box boxes[app::MaxTasks]{};
    Box* box(uint32_t id) {
        for (auto& b:boxes) if (id && b.owner==id) return &b;
        return nullptr;
    }
    const Box* box(uint32_t id) const {
        for (const auto& b:boxes) if (id && b.owner==id) return &b;
        return nullptr;
    }
public:
    static bool validName(const char* name) {
        if (!name || !name[0]) return false;
        for (unsigned i=0;i<IpcNameBytes;++i) {
            const char c=name[i];
            if (!c) return true;
            if (!(c>='a'&&c<='z') && !(c>='A'&&c<='Z') && !(c>='0'&&c<='9') &&
                c!='.' && c!='_' && c!='-') return false;
        }
        return false;
    }
    uint32_t find(const char* name) const {
        if (!validName(name)) return BadArgument;
        for (const auto& b:boxes) if (b.owner && !strcmp(name,b.name)) return b.owner;
        return NoPeer;
    }
    uint32_t open(uint32_t id,const char* name) {
        if (!id || id>=0x80000000u || (name && !validName(name))) return BadArgument;
        if (box(id)) return Busy;
        if (name && find(name)!=NoPeer) return NameInUse;
        for (auto& b:boxes) if (!b.owner) {
            b={}; b.owner=id;
            if (name) memcpy(b.name,name,strlen(name)+1);
            return Ok;
        }
        return Busy;
    }
    bool exists(uint32_t id) const { return box(id)!=nullptr; }
    bool rpcActive(uint32_t id) const {const auto* b=box(id);return b && b->rpcPeer;}
    bool pending(uint32_t id) const {
        const auto* b=box(id);
        return b && (b->rpcPeer?(b->rpcReply.sender || !box(b->rpcPeer)):b->count!=0);
    }
    uint32_t close(uint32_t id) {
        auto* b=box(id);
        if (!b) return NoPeer;
        *b={}; // Drop only this destination's queued messages and name.
        return Ok;
    }
    uint32_t send(uint32_t from,uint32_t to,uint32_t type,uint32_t token,const void* data,uint32_t size) {
        if (size>IpcPayload || (size && !data)) return BadArgument;
        if (!box(from)) return NoPeer;
        auto* b=box(to);
        if (!b) return NoPeer;
        IpcMessage m{from,type,token,size};
        if (size) memcpy(m.data,data,size);
        return b->push(m);
    }
    uint32_t receive(uint32_t id,IpcMessage& out) {
        auto* b=box(id);
        if (!b) return NoPeer;
        return b->pop(out);
    }
    uint32_t beginCall(uint32_t from,const IpcCallRequest& r,const void* data) {
        if(!r.destination || r.destination==from || !r.token || !r.replyType)return BadArgument;
        auto* b=box(from);
        if(!b || !box(r.destination))return NoPeer;
        if(b->rpcPeer)return Busy;
        b->rpcPeer=r.destination;b->rpcType=r.replyType;b->rpcToken=r.token;b->rpcReply={};
        const auto rc=send(from,r.destination,r.type,r.token,data,r.bytes);
        if(rc!=Ok)b->cancelRpc();
        return rc;
    }
    uint32_t reply(uint32_t from,uint32_t to,uint32_t type,uint32_t token,const void* data,uint32_t bytes) {
        if(bytes>IpcPayload || (bytes && !data))return BadArgument;
        auto* b=box(to);
        if(!box(from) || !b || !b->rpcPeer)return NoPeer;
        if(b->rpcPeer!=from || b->rpcType!=type || b->rpcToken!=token)return Denied;
        if(b->rpcReply.sender)return Busy;
        b->rpcReply={from,type,token,bytes};
        if(bytes)memcpy(b->rpcReply.data,data,bytes);
        return Ok;
    }
    uint32_t callResult(uint32_t id,IpcMessage& out) {
        auto* b=box(id);
        if(!b || !b->rpcPeer)return NoPeer;
        if(b->rpcReply.sender){out=b->rpcReply;b->cancelRpc();return Ok;}
        if(!box(b->rpcPeer)){b->cancelRpc();return NoPeer;}
        return Empty;
    }
    void cancelCall(uint32_t id) {if(auto* b=box(id))b->cancelRpc();}
    unsigned size() const {
        unsigned n=0; for (const auto& b:boxes) if (b.owner) ++n; return n;
    }
    unsigned queued() const {
        unsigned n=0; for (const auto& b:boxes) n+=b.count+(b.rpcReply.sender?1u:0u); return n;
    }
};
static_assert(sizeof(Table)<=65536,"bounded IPC state");
}
