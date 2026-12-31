// Execute the Files client against a simulated clock and IPC transport.
// The publication cursor, grants and reply validation use production code.
#include "core/preview_protocol.hpp"
#include "core/file_changes.hpp"
#include "core/shared.hpp"
#include <cstdio>
#include <cstdlib>

#define CHECK(v) do{if(!(v)){std::fprintf(stderr,"preview.cpp:%d %s\n",__LINE__,#v);std::exit(1);}}while(0)
namespace fixture {
using namespace os;
struct Slot { shared::Object access;preview::Block block;preview::Request sent; };
Slot slots[4]{};
Slot& slot(uint32_t h){for(auto& s:slots)if(s.access.handle==h)return s;std::abort();}
uint32_t pid=1,service=40,now=0xfffffff9u,last=0,sends=0,connects=0;
bool lowMemory=false,queueFull=false;
FileChanges changes{};
void mapWorker(Slot& s){
    CHECK(s.access.canMap(service,user::SharedReadWrite)==user::Ok);
    s.access.find(service)->mapped=user::SharedReadWrite;
}
void unmapWorker(Slot& s){
    s.access.unmapped(*s.access.find(service));
    if(s.access.disposable())s.access={};
}
void complete(Slot& s){
    s.block.reply=s.sent;s.block.status=format::Status::Ok;
    auto& r=s.block.result;
    r.info={format::Abi,sizeof(format::Info),format::Utf8,format::Kind::Text,
            format::Metadata|format::DecodePreview,0,0,"UTF-8",2};
    r.bytes=2;r.data[0]=0xd0;r.data[1]=0x9f;r.data[2]=0;
    s.block.done=s.sent.serial;
}
}
namespace os::user {
using namespace fixture;
uint32_t current(){return pid;}
uint32_t ticks(){return now;}
void log(const char*){}
uint32_t invoke(Call c){CHECK(c==Call::PreviewConnect);++connects;return service;}
uint32_t ipcOpen(){return Busy;} // another consumer owns Files' mailbox
uint32_t ipcClose(){std::abort();}
uint32_t ipcFind(const char* name){CHECK(!strcmp(name,preview::Endpoint));return service;}
uint32_t ipcSend(uint32_t to,uint32_t type,uint32_t token,const void* data,uint32_t bytes){
    CHECK(to==service && type==preview::RequestType && bytes==sizeof(preview::Request));
    if(queueFull)return QueueFull;
    const auto& r=*static_cast<const preview::Request*>(data);++sends;
    CHECK(r.session==pid && r.serial==token && r.handle==last);
    slot(r.handle).sent=r;return Ok;
}
uint32_t fileWatch(uint32_t since,uint32_t mask,FileWatchResult& out,uint32_t timeout){
    CHECK(!timeout);out={changes.revision,changes.changed(since,mask)};return Ok;
}
uint32_t sharedCreate(uint32_t bytes){
    if(lowMemory)return Unavailable;
    for(auto& s:slots)if(!s.access.handle){
        memset(&s.block,0,sizeof s.block);
        s.access.handle=++last;s.access.owner=pid;s.access.bytes=bytes;
        s.access.grants[0]={pid,SharedReadWrite,0};return last;
    }
    return Busy;
}
uint32_t sharedGrant(uint32_t h,uint32_t target,uint32_t rights){
    return slot(h).access.grant(pid,target,rights);
}
uint32_t sharedMap(uint32_t h,uint32_t rights,SharedView& view){
    auto& o=slot(h).access;CHECK(o.canMap(pid,rights)==Ok);o.find(pid)->mapped=rights;
    view={h,o.bytes,o.bytes,rights};return Ok;
}
uint32_t sharedClose(uint32_t h){
    auto& o=slot(h).access;CHECK(o.owner==pid);
    o.unmapped(*o.find(pid));o.retire();if(o.disposable())o={};return Ok;
}
}
namespace os::preview {Block* mapped(const user::SharedView& v){return &fixture::slot(v.address).block;}}
#define OS_PREVIEW_HOST
#include "apps/preview_client.hpp"

int main(){
    using namespace os;using namespace fixture;using format::Status;
    Path a,b;CHECK(Path::parse("C:\\hello.txt",a)==Error::ok && Path::parse("D:\\image.png",b)==Error::ok);
    preview::Client first,second;
    CHECK(!first.tick() && !connects && !sends);
    CHECK(first.select(a));now+=14;
    CHECK(!first.tick() && !connects); // clock wrap
    CHECK(first.select(b) && !first.select(b));now+=15;CHECK(!first.tick() && sends==1);
    auto& old=slot(last);mapWorker(old);
    CHECK(first.select(a) && old.block.cancelled && !old.access.owner && !first.result());
    now+=15;CHECK(!first.tick() && sends==2);
    complete(old);unmapWorker(old); // late reply to retired handle
    CHECK(!first.tick() && first.pending() && !first.result());
    auto& current=slot(last);mapWorker(current);complete(current);
    CHECK(!first.tick() && !first.result()); // grant not yet revocable
    unmapWorker(current);CHECK(first.tick() && first.status()==Status::Ok && first.result());
    for(unsigned i=0;i<20;++i)CHECK(!first.select(a) && !first.tick() && sends==2);
    pid=2;CHECK(second.select(b));now+=15;CHECK(!second.tick());
    auto& other=slot(last);complete(other);
    CHECK(second.tick() && second.result() && first.result()!=second.result());
    changes.publish('C'); // same length replacement, or removal + remount
    CHECK(!second.tick() && second.result());
    pid=1;CHECK(first.tick() && first.pending() && !first.result());
    now+=15;CHECK(!first.tick());auto& stale=slot(last);complete(stale);changes.publish('C');
    CHECK(first.tick() && !first.result());now+=15;
    CHECK(!first.tick());auto& wrong=slot(last);complete(wrong);++wrong.block.reply.session;
    CHECK(first.tick() && !first.result() && first.status()==Status::Invalid);
    CHECK(first.select(b));lowMemory=true;now+=15;
    CHECK(first.tick() && first.status()==Status::NoMemory && !first.result());lowMemory=false;
    CHECK(first.select(a));now+=15;queueFull=true;CHECK(!first.tick());queueFull=false;
    now+=5;CHECK(!first.tick());++service;CHECK(first.tick() && first.status()==Status::Missing);
    CHECK(first.select(b));now+=15;CHECK(!first.tick());now+=preview::TimeoutTicks;
    CHECK(first.tick() && first.status()==Status::Cancelled && !first.result());
    CHECK(first.select(a));now+=15;CHECK(!first.tick());
    auto& closing=slot(last);mapWorker(closing);first.shutdown();
    CHECK(closing.block.cancelled && !closing.access.owner);unmapWorker(closing);
    pid=2;second.shutdown();
    for(auto& s:slots)CHECK(!s.access.handle);
    auto& sample=slots[0];complete(sample);auto& r=sample.block.result;
    CHECK(preview::validResult(r,Status::Ok));
    r.data[1]=0;CHECK(!preview::validResult(r,Status::Ok));r.data[1]=0x9f;
    r.bytes=0xffffffffu;CHECK(!preview::validResult(r,Status::Ok));
    r.info={format::Abi,sizeof(format::Info),format::Png,format::Kind::Image,
            format::Metadata|format::DecodePreview,640,480,"PNG",4000};
    r.width=r.stride=320;r.height=240;r.bytes=preview::DataBytes;
    CHECK(preview::validResult(r,Status::Ok));r.stride=0xffffffffu;
    CHECK(!preview::validResult(r,Status::Ok));r.stride=320;
    ++r.info.abi;CHECK(!preview::validResult(r,Status::Ok));--r.info.abi;
    memset(r.info.label,'X',16);CHECK(!preview::validResult(r,Status::Ok));
    std::puts("Preview client, delayed replies, cancellation, drive versions, grant teardown and bounds PASS");
}
