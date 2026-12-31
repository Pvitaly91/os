#include "core/ipc.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"ipc.cpp:%d %s\n",__LINE__,#v); std::exit(1); } } while(0)
int main() {
    using namespace os;
    using namespace user;
    ipc::Table t{};
    CHECK(sizeof(t)<=65536 && !t.size() && !t.queued());
    CHECK(t.open(0,"x")==BadArgument && t.open(1,"bad name")==BadArgument);
    CHECK(t.open(1,"") == BadArgument && t.find("wrong/name")==BadArgument);
    CHECK(t.open(1,"server")==Ok && t.open(1,"new")==Busy);
    CHECK(t.open(2,"server")==NameInUse && t.open(2,nullptr)==Ok);
    CHECK(t.find("server")==1 && t.find("Server")==NoPeer);
    CHECK(t.send(3,1,1,1,nullptr,0)==NoPeer && t.send(2,3,1,1,nullptr,0)==NoPeer);
    CHECK(t.send(2,1,1,1,nullptr,1)==BadArgument &&
          t.send(2,1,1,1,nullptr,IpcPayload+1)==BadArgument);
    IpcMessage m{};
    CHECK(t.receive(1,m)==Empty && t.receive(3,m)==NoPeer);
    // Ring buffer wrap, independent inboxes, immutable copies, exact order.
    for (unsigned loop=0;loop<1000;++loop) {
        for (unsigned i=0;i<IpcDepth;++i) {
            uint8_t data[IpcPayload]; memset(data,i+1,sizeof data);
            CHECK(t.send(2,1,17,i,data,sizeof data)==Ok);
            memset(data,0,sizeof data);
        }
        CHECK(t.pending(1) && !t.pending(2) && t.queued()==IpcDepth);
        CHECK(t.send(2,1,0,0,nullptr,0)==QueueFull);
        CHECK(t.send(1,2,99,42,nullptr,0)==Ok);
        for(unsigned i=0;i<IpcDepth;++i) {
            CHECK(t.receive(1,m)==Ok && m.sender==2 && m.type==17 && m.token==i && m.bytes==IpcPayload);
            for(auto ch:m.data) CHECK(ch==i+1);
        }
        CHECK(t.receive(2,m)==Ok && m.sender==1 && m.type==99 && m.token==42 && m.bytes==0);
        for(auto ch:m.data) CHECK(!ch);
        CHECK(t.receive(1,m)==Empty && !t.queued());
    }
    // Reserved RPC reply survives a full normal FIFO, wrong sender/type/token,
    // late reply after cancellation and peer exit. Ordinary messages remain.
    CHECK(t.open(3,nullptr)==Ok);
    for(unsigned i=0;i<IpcDepth;++i)CHECK(t.send(2,1,80,i,nullptr,0)==Ok);
    IpcCallRequest r{2,90,17,0,0,91,0,100};
    CHECK(t.beginCall(1,r,nullptr)==Ok && t.rpcActive(1) && !t.pending(1));
    CHECK(t.receive(2,m)==Ok && m.token==17 && m.type==90);
    CHECK(t.reply(3,1,91,17,nullptr,0)==Denied);
    CHECK(t.reply(2,1,92,17,nullptr,0)==Denied && t.reply(2,1,91,18,nullptr,0)==Denied);
    CHECK(t.reply(2,1,91,17,"x",1)==Ok && t.pending(1));
    CHECK(t.callResult(1,m)==Ok && m.sender==2 && m.data[0]=='x' && !t.rpcActive(1));
    CHECK(t.reply(2,1,91,17,nullptr,0)==NoPeer);
    for(unsigned i=0;i<IpcDepth;++i)CHECK(t.receive(1,m)==Ok && m.type==80 && m.token==i);
    CHECK(t.beginCall(1,r,nullptr)==Ok && t.receive(2,m)==Ok);
    t.cancelCall(1);
    CHECK(t.reply(2,1,91,17,nullptr,0)==NoPeer && t.receive(1,m)==Empty);
    CHECK(t.beginCall(1,r,nullptr)==Ok && t.close(2)==Ok && t.pending(1));
    // Closing and reopening the same PID must not revive an old call.
    CHECK(t.open(2,nullptr)==Ok && t.reply(2,1,91,17,nullptr,0)==NoPeer && t.pending(1));
    CHECK(t.callResult(1,m)==NoPeer && !t.rpcActive(1));
    CHECK(t.beginCall(1,r,nullptr)==Ok && t.receive(2,m)==Ok);
    CHECK(t.reply(2,1,91,17,nullptr,0)==Ok && t.close(2)==Ok);
    CHECK(t.callResult(1,m)==Ok && m.sender==2 && t.open(2,nullptr)==Ok && t.close(3)==Ok);
    CHECK(t.send(2,1,1,0,nullptr,0)==Ok && t.send(1,2,2,0,nullptr,0)==Ok);
    CHECK(t.close(1)==Ok && t.find("server")==NoPeer && t.queued()==1);
    CHECK(t.send(2,1,1,0,nullptr,0)==NoPeer && t.receive(2,m)==Ok && m.sender==1);
    CHECK(t.open(3,"server")==Ok && t.receive(3,m)==Empty && t.find("server")==3);
    CHECK(t.close(2)==Ok && t.close(3)==Ok && t.close(3)==NoPeer);
    for (unsigned n=1;n<=app::MaxTasks;++n) CHECK(t.open(n,nullptr)==Ok);
    CHECK(t.open(100,nullptr)==Busy);
    for (unsigned n=1;n<=app::MaxTasks;++n) CHECK(t.close(n)==Ok);
    CHECK(!t.size() && !t.queued());
    std::puts("PASS bounded mailbox FIFO, ownership, isolation, names and lifetime");
}
