#include "apps/user_api.hpp"
#include "apps/ipc_demo.hpp"
#include "apps/shared_demo.hpp"
#include "apps/sync_demo.hpp"
#include "apps/concurrent_demo.hpp"
#include "apps/clipboard_library_demo.hpp"
#include <string.h>

namespace {
using namespace os::user;
using namespace os::shared_demo;
bool handleShared(const IpcMessage& message,bool& done) {
    const auto h=message.token;
    SharedView v{};
    SharedRecord info{};
    if (message.type==Try) {
        if (sharedInfo(h,info)!=Denied || sharedMap(h,SharedRead,v)!=Denied ||
            sharedClose(h)!=Denied || sharedGrant(h,current(),SharedRead)!=Denied) return false;
    } else if (message.type==Modify || message.type==OwnerExit || message.type==ReadFault) {
        const bool fault=message.type==ReadFault;
        const uint32_t rights=fault?SharedRead:SharedReadWrite;
        if (sharedInfo(h,info)!=Ok || info.owner!=message.sender || info.granted!=rights || info.mapped ||
            sharedMap(h,rights,v)!=Ok || !view(v,rights) || !verify(v.address,false) ||
            sharedMap(h,rights,v)!=Busy || sharedClose(h)!=Denied) return false;
        if (fault) {
            if (sharedMap(h,SharedReadWrite,v)!=Denied || invoke(Call::Stats,v.address)!=0) return false;
            log("SHM READONLY FAULT TEST\r\n");
            *reinterpret_cast<volatile uint8_t*>(v.address)=0; // must #PF (CPL3, write, present)
            return false;
        }
        auto* p=reinterpret_cast<volatile uint8_t*>(v.address);
        for (uint32_t i=0;i<Bytes;++i) p[i]=uint8_t(p[i]^0xff);
        if (message.type==OwnerExit) {
            if (ipcSend(message.sender,Ack,h)!=Ok) return false;
            // Wait cooperatively for the owning client to exit. It deliberately
            // leaves its mapping and mailbox open. We retain our own mapping.
            for (unsigned i=0;i<200;++i) {
                if (ipcFind(os::ipc_demo::Client)==NoPeer) {
                    if (sharedInfo(h,info)!=Ok || info.owner || info.mapped!=rights ||
                        info.address!=v.address || !verify(v.address,true) ||
                        sharedMap(h,rights,v)!=Denied || sharedUnmap(h)!=Ok ||
                        sharedInfo(h,info)!=NoPeer) return false;
                    log("SHM OWNER EXIT PASS\r\n");
                    done=true; return true;
                }
                if (!sleep(1)) return false;
            }
            return false;
        }
    } else if (message.type==Retired) {
        if (sharedInfo(h,info)!=Ok || info.owner || info.mapped!=SharedReadWrite ||
            !info.address || !verify(info.address,true) || sharedMap(h,SharedReadWrite,v)!=Denied ||
            sharedUnmap(h)!=Ok || sharedInfo(h,info)!=NoPeer) return false;
    } else return false;
    return ipcSend(message.sender,Ack,h)==Ok;
}
bool handleSync(const IpcMessage& m,bool& done) {
    using namespace os::sync_demo;
    const auto h=m.token;
    if (m.type==Access) {
        SyncRecord r{};
        if (syncInfo(h,r)!=Denied || syncWait(h,0)!=Denied ||
            syncSignal(h)!=Denied || syncClose(h)!=Denied ||
            syncGrant(h,current(),SyncAll)!=Denied) return false;
    } else if (m.type==Work) {
        WorkArgs args{};
        if (m.bytes!=sizeof(args)) return false;
        memcpy(&args,m.data,sizeof(args));
        SharedView v{};
        if (syncWait(h,200)!=Ok || sharedMap(args.shared,SharedReadWrite,v)!=Ok || v.bytes<4) return false;
        auto* count=reinterpret_cast<volatile uint32_t*>(v.address);
        if (*count!=1000) return false;
        for (unsigned i=0;i<1000;++i) ++*count;
        if (syncSignal(h)!=Ok || sharedUnmap(args.shared)!=Ok ||
            !sleep(3) || syncSignal(args.event)!=Ok || syncWait(args.semaphore,200)!=Ok) return false;
        log("SYNC PEER WORK PASS\r\n");
    } else if (m.type==CloseWait) {
        if (syncWait(h,SyncForever)!=NoPeer) return false;
        log("SYNC CLOSE WAKE PASS\r\n");
    } else if (m.type==FaultHolder) {
        if (syncWait(h,100)!=Ok || ipcSend(m.sender,os::sync_demo::Ack,h)!=Ok || !sleep(5)) return false;
        log("SYNC HOLDER FAULT TEST\r\n");
        (void)*reinterpret_cast<volatile uint32_t*>(0x10000);
        return false;
    } else if (m.type==StopWait) {
        const auto event=syncCreate(ManualEvent);
        if (!handle(event) || syncWait(event)!=Interrupted) return false;
        log("SYNC SHUTDOWN WAKE PASS\r\n");
        done=true; return true;
    } else return false;
    return ipcSend(m.sender,os::sync_demo::Ack,h)==Ok;
}
}

// Independent Ring 3 service. No UI, filesystem or device rights.
extern "C" void app_main(unsigned) {
    using namespace os::user;
    using namespace os::ipc_demo;
    os::clipboard_library_demo::Args clip{};
    if(appArguments(&clip,sizeof clip)==sizeof clip && clip.magic==os::clipboard_library_demo::Magic)
        os::clipboard_library_demo::probe(clip);
    if (invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=(Basic|Ipc|Shared|Sync) ||
        invoke(Call::FileMask)!=Denied || invoke(Call::TaskStart,15)!=Denied ||
        ipcOpen(Service)!=Ok) {
        log("IPC SERVER ERROR\r\n");
    } else {
        log("IPC SERVER READY\r\n");
        for (;;) {
            IpcMessage message{};
            const auto result=ipcReceive(message);
            if (result==Interrupted) { log("IPC SERVER INTERRUPTED\r\n"); break; }
            if (result!=Ok) { log("IPC SERVER ERROR\r\n"); break; }
            if(message.type==os::concurrent_demo::Start){
                using namespace os::concurrent_demo;
                Args args{};SharedView view{};IpcMessage finish{};
                if(message.bytes!=sizeof args){log("CONCURRENT PEER ERROR\r\n");break;}
                memcpy(&args,message.data,sizeof args);
                if(sharedMap(args.shared,SharedReadWrite,view)!=Ok||view.bytes!=SharedBytes||
                   ipcReply(message.sender,Started,message.token,nullptr,0)!=Ok||!exercise(args,view,false,message.sender)||
                   ipcReceive(finish,300)!=Ok||finish.sender!=message.sender||finish.type!=Finish||finish.token!=message.token||
                   sharedUnmap(args.shared)!=Ok||ipcSend(message.sender,Done,message.token)!=Ok){
                    log("CONCURRENT PEER ERROR\r\n");break;
                }
                log("CONCURRENT PEER PASS\r\n");
            }else if(message.type==os::concurrent_demo::Echo){
                if(ipcReply(message.sender,os::concurrent_demo::EchoReply,message.token,message.data,message.bytes)!=Ok){log("CONCURRENT PEER ERROR\r\n");break;}
            }else if(message.type==os::concurrent_demo::Reopen){
                using namespace os::concurrent_demo;
                if(ipcClose()!=Ok||ipcOpen(Service)!=Ok||
                   ipcReply(message.sender,Reopened,message.token,nullptr,0)!=NoPeer||
                   ipcSend(message.sender,Reopened,message.token)!=Ok){
                    log("CONCURRENT PEER ERROR\r\n");break;
                }
            }else if (message.type>=os::sync_demo::Access) {
                bool done=false;
                if (!handleSync(message,done)) { log("SYNC SERVER ERROR\r\n"); break; }
                if (done) break;
            } else if (message.type>=os::shared_demo::Try) {
                bool done=false;
                if (!handleShared(message,done)) { log("SHM SERVER ERROR\r\n"); break; }
                if (done) break;
            } else if (message.type==Ping) {
                if (!sleep(3)) { log("IPC SERVER INTERRUPTED\r\n"); break; }
                const auto rc=ipcSend(message.sender,Pong,message.token,message.data,message.bytes);
                if (rc!=Ok && rc!=NoPeer && rc!=Interrupted) { log("IPC SERVER ERROR\r\n"); break; }
            } else if (message.type==Stop) {
                if (ipcSend(message.sender,Stopped,message.token)!=Ok) log("IPC SERVER ERROR\r\n");
                log("IPC SERVER EXIT\r\n");
                break;
            } else if (message.type==Fault) {
                // Explicit diagnostic request; a user-mode #PF must reap the
                // service and its registered name without affecting the caller.
                log("IPC SERVER FAULT TEST\r\n");
                (void)*reinterpret_cast<volatile uint32_t*>(0x10000);
                log("IPC SERVER ERROR\r\n");
                break;
            }
        }
    }
    // Intentionally don't close: task teardown must unregister automatically.
    invoke(Call::Exit);
    for (;;) {}
}
