#include "apps/user_api.hpp"
#include "core/clipboard_store.hpp"

namespace {
using namespace os::user;
using namespace os::clipboard;
uint32_t handle(Store& store,const Request& r,uint32_t sender) {
    if(!validRequest(r))return BadArgument;
    if(r.operation==Query)return Ok;
    if(r.operation==Clear)return store.clear(r.expected);
    if(r.operation==HistoryRestore)return store.restore(r.expected,r.items);
    if(r.operation==HistoryClear)return store.clearHistory(r.expected);
    SharedRecord info{};
    auto rc=sharedInfo(r.shared,info);
    if(rc!=Ok)return rc;
    const uint32_t rights=r.operation==Set?SharedRead:SharedReadWrite;
    if(info.owner!=sender || (info.granted&rights)!=rights)return Denied;
    if(info.bytes<r.bytes)return BadArgument;
    SharedView view{};
    rc=sharedMap(r.shared,rights,view);
    if(rc!=Ok)return rc;
    auto* buffer=reinterpret_cast<void*>(view.address);
    if(r.operation==HistoryList){HistoryCatalog catalog{};store.list(catalog);memcpy(buffer,&catalog,sizeof catalog);rc=Ok;}
    else rc=r.operation==Set?store.set(r,buffer):store.get(r.expected,buffer,r.bytes);
    const auto unmap=sharedUnmap(r.shared);
    return unmap==Ok?rc:unmap;
}
void serve() {
    if(ipcOpen(Endpoint)!=Ok){log("CLIP SERVICE ERROR\r\n");return;}
    Store store(allocate,release);
    struct Waiter {uint32_t sender,token,generation,deadline;};
    Waiter waiters[os::app::MaxTasks]{};
    log("CLIP SERVICE READY\r\n");
    for(;;) {
        // Waiters live only in the service, not in the clipboard data.
        // Sleep until the next request or subscription deadline.
        const auto now=ticks();
        uint32_t delay=IpcForever;
        for(auto& w:waiters)if(w.sender){
            const bool changed=w.generation!=store.info().generation;
            const bool expired=int32_t(now-w.deadline)>=0;
            if(changed || expired){
                const Reply reply{Protocol,changed?Ok:Timeout,store.info()};
                (void)ipcReply(w.sender,ReplyType,w.token,&reply,sizeof reply);
                w={};
            }else if(w.deadline-now<delay)delay=w.deadline-now;
        }
        IpcMessage m{};
        const auto received=ipcReceive(m,delay);
        if(received==Interrupted)break;
        if(received==Timeout || received==Empty)continue;
        if(received!=Ok){log("CLIP SERVICE ERROR\r\n");break;}
        const bool rpc=m.type==RpcRequestType;
        if(!rpc && m.type!=RequestType)continue;
        Request r{};
        uint32_t rc=BadArgument;
        if(m.bytes==sizeof r){
            memcpy(&r,m.data,sizeof r);
            if(r.operation==WaitChange){
                if(rpc && validRequest(r)){
                    if(r.expected!=store.info().generation)rc=Ok;
                    else {
                        Waiter* available=nullptr;
                        for(auto& w:waiters){
                            if(w.sender==m.sender){available=&w;break;}
                            if(!w.sender && !available)available=&w;
                        }
                        if(available){*available={m.sender,m.token,r.expected,ticks()+r.bytes};continue;}
                        rc=Busy;
                    }
                }
            }else rc=handle(store,r,m.sender);
        }
        const Reply reply{Protocol,rc,store.info()};
        // Never stall every clipboard client behind a full/dead mailbox.
        // Clients use bounded waits and resynchronize with Query after timeout.
        if(rpc)(void)ipcReply(m.sender,ReplyType,m.token,&reply,sizeof reply);
        else (void)ipcSend(m.sender,ReplyType,m.token,&reply,sizeof reply);
    }
    log("CLIP SERVICE EXIT\r\n");
}
}
extern "C" void app_main(unsigned) {
    serve();
    os::user::exit();
}
