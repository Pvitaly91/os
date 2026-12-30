#include "apps/user_api.hpp"
#include "apps/device_api.hpp"
#include "apps/driver_api.hpp"
#include "apps/clipboard_demo.hpp"
#include "apps/clipboard_library_demo.hpp"
#include "apps/fileops_demo.hpp"
#include "apps/recycle_demo.hpp"
#include "apps/history_demo.hpp"
#include "apps/ipc_demo.hpp"
#include "apps/shared_demo.hpp"
#include "apps/sync_demo.hpp"
#include "apps/application_demo.hpp"
#include "apps/library_demo.hpp"
#include "apps/memory_demo.hpp"
#include "core/devices.h"
#include "fs/files.hpp"
#include <string.h>

namespace {
using namespace os;
using namespace os::user;
template<class T> uint32_t call(Call c,const T& r) { return invoke(c,address(&r)); }
bool deviceChecks(){
    pnp::Status p{};
    if(pnpStatus(p)!=Ok||invoke(Call::PnpStatus,0x10000)!=BadAddress||
       !(p.flags&pnp::Active)||!p.revision)return false;
    device::Catalog c{};
    if(deviceCatalog(c)!=Ok || !c.count || (c.flags&device::Incomplete) ||
       invoke(Call::DeviceCatalog,0x10000)!=BadAddress || invoke(Call::DeviceRecord,0)!=BadAddress)return false;
    device::Record r{};
    r.id=0xfeed;
    if(deviceRead(c.count,r)!=BadArgument || r.id!=0xfeed ||
       call(Call::DeviceRecord,device::ReadRequest{0,0x10000})!=BadAddress)return false;
    unsigned seen=0,pci=0;uint32_t network=0,uhci=0,ohci=0,ehci=0,xhci=0;
    for(unsigned i=0;i<c.count;++i){
        if(deviceRead(i,r)!=Ok || !r.id || r.barCount>6)return false;
        if(r.bus==device::Pci){
            if(r.id!=(device::PciIdBase|r.bdf) || !(r.pciId&65535) || (r.pciId&65535)==65535)return false;
            ++pci;
            if(usb_pci_type(r.pciClass)==USB_HC_UHCI&&r.state==device::Ready&&r.driver==uint32_t(module::Id::Uhci)){uhci=r.id;log("DEVICE API UHCI READY\r\n");}
            if(usb_pci_type(r.pciClass)==USB_HC_OHCI&&r.state==device::Ready&&r.driver==uint32_t(module::Id::Ohci)){ohci=r.id;log("DEVICE API OHCI READY\r\n");}
            if(usb_pci_type(r.pciClass)==USB_HC_EHCI&&r.state==device::Ready&&r.driver==uint32_t(module::Id::Ehci)){ehci=r.id;log("DEVICE API EHCI READY\r\n");}
            if(usb_pci_type(r.pciClass)==USB_HC_XHCI&&r.state==device::Ready&&r.driver==uint32_t(module::Id::Xhci)){xhci=r.id;log("DEVICE API XHCI READY\r\n");} if(r.pciId==0x813910ec && r.state==device::Ready && r.driver==uint32_t(module::Id::Network)){
                network=r.id;log("DEVICE API RTL8139 READY\r\n");
            }
        }else if(r.state==device::Ready){
            if(r.id==device::BootCpu)seen|=1;
            if(r.id==device::ManagedMemory && r.capacityLow)seen|=2;
            if(r.id==device::Pic)seen|=4;
            if(r.id==device::Vga)seen|=8;
            if(r.id==device::Ps2Keyboard)seen|=16;
            if(r.id==device::AtaMaster && r.capacityLow){seen|=32;log("DEVICE API ATA MASTER READY\r\n");}
            if(r.id==device::AtaSlave && r.capacityLow)log("DEVICE API ATA SLAVE READY\r\n");
        }
    }
    for(unsigned i=0;i<c.count;++i){
        if(deviceRead(i,r)!=Ok)return false;if(r.bus!=device::UsbBus)continue;
        if(r.id<=device::UsbIdBase||!r.port||!r.bdf||(!r.auxPort||(r.auxPort&(r.auxPort-1))||r.auxPort>USB_SUPER_PLUS)||!r.pciId||r.barCount||r.driver)return false;
        device::Record parent{};bool found=false;
        for(unsigned j=0;j<c.count;++j){if(deviceRead(j,parent)!=Ok)return false;if(parent.id==r.bdf){found=true;break;}}
        if(!found||parent.kind!=device::Usb||(parent.bus!=device::Pci&&parent.bus!=device::UsbBus)||
           (parent.bus==device::UsbBus&&(parent.id>=r.id||r.port>parent.capacityLow)))return false;
    }
    log("USB INVENTORY PASS\r\n");
    driver::Catalog catalog{};
    if(driverCatalog(catalog)!=Ok||catalog.count!=driver::Count||
       invoke(Call::DriverCatalog,0x10000)!=BadAddress||invoke(Call::DriverRecord,0)!=BadAddress||
       invoke(Call::DriverConfigure,0)!=Denied)return false;
    driver::Record dr{};dr.id=0xfeed;
    if(driverRead(catalog.count,dr)!=BadArgument||dr.id!=0xfeed)return false;
    for(unsigned i=0;i<catalog.count;++i){
        if(driverRead(i,dr)!=Ok||dr.id!=uint32_t(driver::specs[i].id)||dr.abi!=module::Abi)return false;
        if((dr.flags&driver::Required)&&(!dr.bootEnabled||!dr.nextEnabled||dr.state!=driver::Loaded))return false;
        if(!dr.bootEnabled&&dr.state!=driver::Disabled)return false;
        if(dr.deviceId){
            bool found=false;for(unsigned j=0;j<c.count;++j){if(deviceRead(j,r)!=Ok)return false;if(r.id==dr.deviceId){
                found=r.driver==dr.id&&(dr.state!=driver::Loaded||r.state==device::Ready)&&(dr.state!=driver::Disabled||r.state==device::DriverDisabled);break;
            }}
            if(!found)return false;
        }
    }
    log("DRIVER API PASS\r\n");
    resource::Catalog resources{};
    if(resourceCatalog(resources)!=Ok||!resources.count||resources.flags||
       invoke(Call::ResourceCatalog,0x10000)!=BadAddress||
       invoke(Call::ResourceRecord,0)!=BadAddress)return false;
    resource::Record rr{};rr.owner=0xfeed;
    if(resourceRead(resources.count,rr)!=BadArgument||rr.owner!=0xfeed||
       call(Call::ResourceRecord,resource::ReadRequest{0,0x10000})!=BadAddress)return false;
    unsigned fixed=0,dma=0,io=0,usbDma=0,ohciDma=0,ehciDma=0,xhciDma=0;
    for(unsigned i=0;i<resources.count;++i){
        if(resourceRead(i,rr)!=Ok||!resource::valid(rr))return false;
        if(rr.flags&resource::Fixed)++fixed;
        if(rr.kind==resource::DmaBuffer){
            if(rr.base)return false;
            if(rr.owner==network)++dma;else if(rr.owner==uhci)++usbDma;else if(rr.owner==ohci)++ohciDma;else if(rr.owner==ehci)++ehciDma;else if(rr.owner==xhci)++xhciDma;else return false;
        }
        if(network&&rr.owner==network&&rr.kind==resource::Io&&rr.slot==0&&rr.size==256&&
            !(rr.flags&(resource::Conflict|resource::Estimated)))++io;
    }
    if(!fixed||(network?(dma!=2||io!=1):dma!=0)||(uhci?usbDma!=4:usbDma!=0)||(ohci?ohciDma!=5:ohciDma!=0)||(ehci?ehciDma!=4:ehciDma!=0)||(xhci?xhciDma!=10:xhciDma!=0))return false;
    log("RESOURCE API PASS\r\n");
    log("PNP API PASS\r\n");
    return seen==63 && pci!=0;
}
uint32_t stat(const char* p,FileInfo& info) { return call(Call::FileStat,StatRequest{address(p),address(&info)}); }
uint32_t read(const char* p,void* b,uint32_t n,uint32_t& got,uint32_t offset=0) {
    return call(Call::FileRead,ReadRequest{address(p),address(b),n,address(&got),offset,0});
}
uint32_t write(Call c,const char* p,const void* b,uint32_t n) {
    return call(c,WriteRequest{address(p),address(b),n});
}
bool checks() {
    if (invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=ForegroundCaps || invoke(Call::WindowCreate)!=Denied ||
        invoke(Call::PanelReceive,0)!=Denied || invoke(Call::PanelReply,0)!=Denied ||
        invoke(Call::WmReceive,0)!=Denied || invoke(Call::WmReply,0)!=Denied ||
        invoke(Call::SurfaceAcquire,0)!=Denied || invoke(Call::SurfaceSubmit,0)!=Denied || invoke(Call::SurfaceFont,0)!=Denied ||
        !(invoke(Call::FileMask)&(1u<<2))) return false;
    DiskInfo disk{};
    FileInfo info{}, file{};
    ListResult page{};
    if (call(Call::FileSpace,SpaceRequest{'C',address(&disk)}) || !disk.capacity ||
        stat("C:\\HELLO.TXT",file) || !file.size || file.flags&Directory ||
        call(Call::FileList,ListRequest{address("C:\\"),0,address(&info),1,address(&page)}) ||
        page.count!=1 || page.next!=1 || !info.name[0]) return false;
    if (call(Call::FileList,ListRequest{address("C:\\"),page.next,address(&info),1,address(&page)}) ||
        page.count!=1) return false;
    char bytes[16]{},next[15]{}; uint32_t got=0,second=0;
    if (read("C:\\HELLO.TXT",bytes,sizeof(bytes),got) || !got ||
        read("C:\\HELLO.TXT",next,sizeof(next),second,1) || second+1!=got ||
        memcmp(bytes+1,next,second)) return false;
    if (call(Call::FileStat,StatRequest{address("C:\\HELLO.TXT"),0x10000})!=BadAddress ||
        call(Call::FileRead,ReadRequest{address("C:\\HELLO.TXT"),address(bytes),MaxTransfer+1,address(&got),0,0})!=BadArgument ||
        call(Call::FileList,ListRequest{address("C:\\"),0,address(&info),MaxEntries+1,address(&page)})!=BadArgument ||
        invoke(Call::FileMkdir,address("C:\\OS\\../OS/SYSCALL"))!=uint32_t(Error::denied) ||
        invoke(Call::FileRemove,address("C:\\OS\\KERNEL.BIN"))!=uint32_t(Error::denied) ||
        invoke(Call::TaskStart,uint32_t(module::Id::Manager))!=BadArgument ||
        invoke(Call::InputEvent,0x10000)!=BadAddress ||
        invoke(Call::Tone,1)!=BadArgument && invoke(Call::Tone,1)!=Unavailable) return false;
    auto* one=static_cast<uint8_t*>(allocate(4096));
    if (!one) return false;
    one[4095]=42;
    bool cross=call(Call::FileRead,ReadRequest{address("C:\\HELLO.TXT"),address(one+4095),2,address(&got),0,0})==BadAddress &&
        one[4095]==42;
    if (!release(one) || !cross) return false;
    TaskRecord rows[app::MaxTasks]{}; uint32_t count=0;
    if (call(Call::TaskList,TaskListRequest{address(rows),app::MaxTasks,address(&count)}) || !count) return false;
    bool self=false;
    for (unsigned i=0;i<count;++i) if (rows[i].id==current() && rows[i].privilege==3 && !rows[i].background) self=true;
    ApplicationMetadataResult meta{};
    if(call(Call::TaskMetadata,TaskMetadataRequest{current(),address(&meta)})!=Ok || strcmp(meta.name,"syscall.app") ||
       call(Call::TaskMetadata,TaskMetadataRequest{current(),0x10000})!=BadAddress)return false;
    InterruptStats irq{};
    const auto link=invoke(Call::Link),tone=invoke(Call::Tone,0);
    return self && invoke(Call::IrqStats,address(&irq))==Ok && irq.frequency==100 &&
           (link<=1 || link==Unavailable) && (tone==Ok || tone==Unavailable);
}
// Only on explicit F2. Never overwrite existing test names; only erase
// entries created by this invocation, including after a failed operation.
bool writeChecks() {
    const char* dir="D:\\SYSCALL",*a="D:\\SYSCALL\\A.TXT",*b="D:\\SYSCALL\\B.TXT";
    const char first[]="Ring 3 file create",last[]="Ring 3 file save";
    bool createdA=false,createdB=false,ok=false;
    FileWatchResult start{},changed{};
    if(fileWatch(0,FileWatchDrives,start,0)!=Ok ||
       fileWatch(start.revision,0,changed,0)!=BadArgument ||
       fileWatch(start.revision,8,changed,2)!=Timeout)return false;
    if (invoke(Call::FileMkdir,address(dir))!=Ok) return false;
    const bool watched=fileWatch(start.revision,8,changed,0)==Ok && changed.changed==8 &&
        changed.revision!=start.revision;
    createdA=write(Call::FileCreate,a,first,sizeof first)==Ok;
    if (createdA) {
        createdB=call(Call::FileCopy,CopyRequest{address(a),address(b),0})==Ok;
        if (createdB) {
            char data[32]{}; uint32_t n=0;
            ok=write(Call::FileCreate,a,first,sizeof first)==uint32_t(Error::exists) &&
                call(Call::FileCopy,CopyRequest{address(a),address(b),0})==uint32_t(Error::exists) &&
                write(Call::FileSave,b,last,sizeof last)==Ok &&
                read(b,data,sizeof data,n)==Ok && n==sizeof last && !memcmp(data,last,n);
        }
    }
    if (createdB) ok=(invoke(Call::FileRemove,address(b))==Ok)&&ok;
    if (createdA) ok=(invoke(Call::FileRemove,address(a))==Ok)&&ok;
    ok=(invoke(Call::FileRemove,address(dir))==Ok)&&ok;
    if(watched && ok)log("FILE WATCH PASS\r\n");
    return watched && ok;
}
uint32_t startIpc() {
    using namespace os::ipc_demo;
    if (ipcFind(Service)!=NoPeer || invoke(Call::TaskStart,uint32_t(module::Id::Ipc))!=Ok) return 0;
    for (unsigned i=0;i<100;++i) {
        const auto id=ipcFind(Service);
        if (id && id<0x80000000u) return id;
        if (!sleep(1)) break;
    }
    return 0;
}
bool waitingIpc(uint32_t peer) {
    TaskRecord rows[app::MaxTasks]{}; uint32_t count=0;
    if (call(Call::TaskList,TaskListRequest{address(rows),app::MaxTasks,address(&count)})!=Ok) return false;
    for (unsigned i=0;i<count;++i)
        if (rows[i].id==peer) return rows[i].privilege==3 && rows[i].background &&
            rows[i].state==uint32_t(app::TaskState::WaitingIpc);
    return false;
}
bool awaitGone(uint32_t peer) {
    using namespace os::ipc_demo;
    for (unsigned i=0;i<100;++i) {
        if (ipcFind(Service)==NoPeer && ipcSend(peer,Ping,0)==NoPeer) return true;
        if (!sleep(1)) break;
    }
    return false;
}
bool localIpc() {
    using namespace os::ipc_demo;
    if (ipcFind(Client)!=NoPeer || ipcOpen("bad name")!=BadArgument || ipcOpen(Client)!=Ok) return false;
    const auto self=current();
    IpcMessage m{};
    bool ok=ipcFind(Client)==self && ipcOpen(Client)==Busy &&
        ipcReceive(m,0)==Empty && ipcSend(0,Ping,0)==NoPeer &&
        ipcSend(self,Ping,0,nullptr,IpcPayload+1)==BadArgument &&
        ipcSend(self,Ping,0,reinterpret_cast<void*>(0x10000),1)==BadAddress &&
        ipcReceive(m,0x80000000u)==BadArgument;
    auto* one=static_cast<uint8_t*>(allocate(4096));
    if (!one) ok=false;
    else {
        one[4095]=42;
        ok=ok && ipcSend(self,Ping,0,one+4095,2)==BadAddress;
        for (unsigned i=0;i<IpcDepth;++i) {
            const uint8_t byte=uint8_t(i+1);
            ok=(ipcSend(self,Ping,i,&byte,1)==Ok)&&ok;
        }
        const IpcReceiveRequest invalid{address(one+4095),0};
        ok=ipcSend(self,Ping,100)==QueueFull &&
           call(Call::IpcReceive,invalid)==BadAddress && one[4095]==42 && ok;
        for (unsigned i=0;i<IpcDepth;++i) {
            ok=ipcReceive(m,0)==Ok && m.sender==self && m.type==Ping &&
                m.token==i && m.bytes==1 && m.data[0]==i+1 && !m.data[1] && ok;
        }
        ok=release(one)&&ok;
    }
    memset(&m,0xa5,sizeof(m));
    const auto before=ticks();
    ok=ipcReceive(m,3)==Timeout && ticks()-before>=3 && m.sender==0xa5a5a5a5u && ok;
    ok=ipcSend(self,Ping,0)==Ok && ok; // Close must discard this queued record.
    ok=ipcClose()==Ok && ipcFind(Client)==NoPeer && ok;
    const bool reopened=ipcOpen(Client)==Ok;
    ok=reopened && ipcReceive(m,0)==Empty && ok;
    if (reopened) ok=(ipcClose()==Ok)&&ok;
    return ok;
}
bool ipcChecks(bool fault) {
    using namespace os::ipc_demo;
    if (!fault && !localIpc()) return false;
    const auto peer=startIpc();
    if (!peer) return false;
    if (ipcOpen(Service)!=NameInUse || ipcOpen(Client)!=Ok) return false;
    bool blocked=false;
    for (unsigned i=0;i<100;++i) {
        if (waitingIpc(peer)) { blocked=true; break; }
        if (!sleep(1)) break;
    }
    bool ok=blocked;
    if (fault) {
        ok=(ipcSend(peer,Fault,99)==Ok && awaitGone(peer))&&ok;
    } else {
        uint8_t data[IpcPayload];
        for (unsigned i=0;i<IpcPayload;++i) data[i]=uint8_t(i^0x5a);
        IpcMessage reply{};
        const auto sent=ticks();
        ok=(ipcSend(peer,Ping,1234,data,sizeof data)==Ok)&&ok;
        memset(data,0,sizeof data);
        ok=ipcReceive(reply,100)==Ok && reply.sender==peer && reply.type==Pong &&
            reply.token==1234 && reply.bytes==IpcPayload && ticks()-sent>=1 && ok;
        for (unsigned i=0;i<IpcPayload;++i) if (reply.data[i]!=uint8_t(i^0x5a)) ok=false;
        ok=ipcSend(peer,Stop,1235)==Ok &&
            ipcReceive(reply,100)==Ok && reply.sender==peer &&
            reply.type==Stopped && reply.token==1235 && !reply.bytes && awaitGone(peer) && ok;
    }
    ok=(ipcClose()==Ok)&&ok;
    return ok;
}
bool handleOk(uint32_t h) { return h && h<0x80000000u; }
bool localShared() {
    MemoryStats before{},after{};
    stats(&before);
    bool ok=sharedCreate(0)==BadArgument && sharedCreate(SharedMaxBytes+1)==BadArgument &&
            sharedClose(0)==NoPeer;
    uint32_t handles[SharedSlots]{};
    for (auto& h:handles) { h=sharedCreate(1); if (!handleOk(h)) ok=false; }
    ok=sharedCreate(1)==Busy && ok;
    if (handleOk(handles[0])) {
        const auto h=handles[0];
        SharedView v{};
        SharedRecord record{};
        const SharedMapRequest bad{h,SharedReadWrite,0x10000};
        ok=call(Call::SharedMap,bad)==BadAddress && sharedInfo(h,record)==Ok && !record.mapped &&
            sharedMap(h,SharedWrite,v)==BadArgument && sharedMap(h,SharedReadWrite,v)==Ok && ok;
        if (v.address) {
            auto* p=reinterpret_cast<volatile uint8_t*>(v.address);
            for (unsigned i=0;i<4096;++i) if (p[i]) ok=false;
            p[0]=0xa5; p[4095]=0x5a;
            ok=!release(const_cast<uint8_t*>(p)) && sharedMap(h,SharedReadWrite,v)==Busy && ok;
            const bool remapped=sharedUnmap(h)==Ok && sharedMap(h,SharedRead,v)==Ok;
            ok=remapped && ok;
            if (remapped) {
                p=reinterpret_cast<volatile uint8_t*>(v.address);
                ok=p[0]==0xa5 && p[4095]==0x5a && invoke(Call::Stats,v.address)==0 && ok;
            }
        }
    }
    for (auto h:handles) if (handleOk(h)) ok=(sharedClose(h)==Ok)&&ok;
    const auto fresh=sharedCreate(1);
    SharedView v{};
    if (handleOk(fresh)) {
        SharedRecord stale{};
        ok=fresh!=handles[0] && sharedInfo(handles[0],stale)==NoPeer && ok;
        if (sharedMap(fresh,SharedReadWrite,v)==Ok) {
            const auto* p=reinterpret_cast<const volatile uint8_t*>(v.address);
            ok=p[0]==0 && p[4095]==0 && ok;
        } else ok=false;
        ok=(sharedClose(fresh)==Ok)&&ok;
    } else ok=false;
    stats(&after);
    return before.freeKiB==after.freeKiB && before.blocks==after.blocks && ok;
}
bool sharedAck(uint32_t peer,uint32_t operation,uint32_t h) {
    IpcMessage reply{};
    return ipcSend(peer,operation,h)==Ok && ipcReceive(reply,100)==Ok &&
        reply.sender==peer && reply.type==os::shared_demo::Ack && reply.token==h && !reply.bytes;
}
bool sharedChecks(bool fault,bool ownerExit) {
    using namespace os::shared_demo;
    using namespace os::ipc_demo;
    if (!fault && !ownerExit && !localShared()) return false;
    const auto peer=startIpc();
    if (!peer || ipcOpen(Client)!=Ok) return false;
    const auto h=sharedCreate(Bytes);
    if (!handleOk(h)) { ipcClose(); return false; }
    SharedView v{};
    SharedRecord info{};
    bool ok=sharedMap(h,SharedReadWrite,v)==Ok && view(v,SharedReadWrite);
    if (ok) {
        auto* p=reinterpret_cast<volatile uint8_t*>(v.address);
        for (uint32_t i=0;i<Rounded;++i) if (p[i]) ok=false;
        for (uint32_t i=0;i<Bytes;++i) p[i]=pattern(i);
        ok=sharedAck(peer,Try,h) &&
            sharedGrant(h,peer,SharedWrite)==BadArgument &&
            sharedGrant(h,peer,SharedRead)==Ok && sharedGrant(h,peer,0)==Ok &&
            sharedAck(peer,Try,h) && ok;
        if (fault) {
            ok=sharedGrant(h,peer,SharedRead)==Ok && ipcSend(peer,ReadFault,h)==Ok &&
                awaitGone(peer) && verify(v.address,false) && sharedGrant(h,peer,0)==NoPeer && ok;
        } else {
            ok=sharedGrant(h,peer,SharedReadWrite)==Ok &&
                sharedAck(peer,ownerExit?OwnerExit:Modify,h) && verify(v.address,true) &&
                sharedGrant(h,peer,SharedRead)==Busy && sharedGrant(h,peer,0)==Busy && ok;
            if (ownerExit && ok) return true; // leave all resources to automatic task teardown
            if (!ownerExit) {
                ok=sharedClose(h)==Ok && invoke(Call::Stats,v.address)==0 && sharedInfo(h,info)==Denied &&
                    sharedAck(peer,Retired,h) && sharedInfo(h,info)==NoPeer && ok;
                IpcMessage reply{};
                ok=ipcSend(peer,Stop,1236)==Ok && ipcReceive(reply,100)==Ok &&
                    reply.sender==peer && reply.type==Stopped && awaitGone(peer) && ok;
            }
        }
    }
    // A failed check may leave a mapping. Close only our own object; normal
    // peer mappings remain valid until its unmap/exit.
    if (sharedInfo(h,info)==Ok && info.owner==current()) ok=(sharedClose(h)==Ok)&&ok;
    return ipcClose()==Ok && ok;
}
bool waitingSync(uint32_t peer,uint32_t& dispatches) {
    TaskRecord rows[app::MaxTasks]{}; uint32_t count=0;
    if (call(Call::TaskList,TaskListRequest{address(rows),app::MaxTasks,address(&count)})!=Ok) return false;
    for (unsigned i=0;i<count;++i) if (rows[i].id==peer && rows[i].state==uint32_t(app::TaskState::WaitingSync)) {
        dispatches=rows[i].dispatches; return true;
    }
    return false;
}
bool awaitSync(uint32_t peer) {
    uint32_t before=0,after=0;
    for (unsigned i=0;i<100;++i) {
        if (waitingSync(peer,before))
            return sleep(5) && waitingSync(peer,after) && before==after;
        if (!sleep(1)) return false;
    }
    return false;
}
bool localSync() {
    MemoryStats before{},after{}; stats(&before);
    if (invoke(Call::SyncCreate,0x10000)!=BadAddress || syncCreate(0)!=BadArgument ||
        syncCreate(Semaphore,2,1)!=BadArgument || syncCreate(Mutex,0,2)!=BadArgument) return false;
    uint32_t handles[SyncSlots]{};
    bool ok=true;
    for (auto& h:handles) { h=syncCreate(AutoEvent); ok=handleOk(h)&&ok; }
    ok=syncCreate(AutoEvent)==Busy && ok;
    for (auto h:handles) if (handleOk(h)) ok=(syncClose(h)==Ok)&&ok;
    auto h=syncCreate(Mutex,1);
    SyncRecord r{};
    if (!handleOk(h)) return false;
    ok=syncInfo(h,r)==Ok && r.holder==current() && r.value==0 &&
        syncWait(h,0)==Busy && syncReset(h)==BadArgument &&
        syncSignal(h,2)==BadArgument && syncSignal(h)==Ok &&
        syncWait(h,0)==Ok && syncSignal(h)==Ok && syncClose(h)==Ok && ok;
    h=syncCreate(Semaphore,2,3);
    const auto start=ticks();
    ok=handleOk(h) && syncWait(h,0)==Ok && syncWait(h,0)==Ok &&
        syncWait(h,0)==Timeout && syncWait(h,3)==Timeout && ticks()-start>=3 &&
        syncSignal(h,4)==BadArgument && syncSignal(h,3)==Ok &&
        syncSignal(h)==BadArgument && syncInfo(h,r)==Ok && r.value==3 &&
        syncClose(h)==Ok && ok;
    h=syncCreate(AutoEvent);
    ok=handleOk(h) && syncSignal(h)==Ok && syncSignal(h)==Ok &&
        syncWait(h,0)==Ok && syncWait(h,0)==Timeout &&
        syncSignal(h)==Ok && syncReset(h)==Ok && syncWait(h,0)==Timeout &&
        syncClose(h)==Ok && ok;
    h=syncCreate(ManualEvent,1);
    ok=handleOk(h) && syncWait(h,0)==Ok && syncWait(h,0)==Ok &&
        syncReset(h)==Ok && syncWait(h,0)==Timeout && syncClose(h)==Ok &&
        syncInfo(h,r)==NoPeer && syncWait(handles[0],0)==NoPeer && ok;
    stats(&after);
    return ok && before.blocks==after.blocks && before.freeKiB==after.freeKiB;
}
bool syncReply(uint32_t peer,uint32_t type,uint32_t token) {
    IpcMessage reply{};
    return ipcReceive(reply,200)==Ok && reply.sender==peer && reply.type==type &&
        reply.token==token && !reply.bytes;
}
bool syncChecks() {
    using namespace os::sync_demo;
    if (!localSync()) return false;
    const auto peer=startIpc();
    if (!peer || ipcOpen(os::ipc_demo::Client)!=Ok) return false;
    const auto mutex=syncCreate(Mutex,1),event=syncCreate(ManualEvent),sem=syncCreate(Semaphore,0,2),
        closing=syncCreate(AutoEvent),shm=sharedCreate(4);
    SharedView v{}; SyncRecord r{};
    bool ok=handleOk(mutex) && handleOk(event) && handleOk(sem) && handleOk(closing) && handleOk(shm) &&
        sharedMap(shm,SharedReadWrite,v)==Ok;
    if (ok) {
        auto* counter=reinterpret_cast<volatile uint32_t*>(v.address);
        const WorkArgs work{shm,event,sem};
        ok=ipcSend(peer,Access,mutex)==Ok && syncReply(peer,Ack,mutex) &&
            syncGrant(mutex,peer,SyncWaitRight)==Ok && syncGrant(event,peer,SyncSignalRight)==Ok &&
            syncGrant(sem,peer,SyncWaitRight)==Ok && sharedGrant(shm,peer,SharedReadWrite)==Ok &&
            ipcSend(peer,Work,mutex,&work,sizeof(work))==Ok && awaitSync(peer) &&
            syncInfo(mutex,r)==Ok && r.holder==current() && r.waiters==1 &&
            syncGrant(mutex,peer,0)==Busy;
        if (ok) {
            for (unsigned i=0;i<1000;++i) ++*counter;
            ok=syncSignal(mutex)==Ok &&
                syncWait(event,100)==Ok && *counter==2000 && syncWait(event,0)==Ok &&
                syncReset(event)==Ok && syncWait(event,0)==Timeout && awaitSync(peer) &&
                syncSignal(sem)==Ok && syncReply(peer,Ack,mutex);
        }
        if (ok) {
            log("SYNC BLOCKED NO DISPATCH PASS\r\n");
            ok=syncGrant(closing,peer,SyncWaitRight)==Ok && ipcSend(peer,CloseWait,closing)==Ok &&
                awaitSync(peer) && syncClose(closing)==Ok && syncReply(peer,Ack,closing) &&
                syncInfo(closing,r)==NoPeer &&
                ipcSend(peer,FaultHolder,mutex)==Ok && syncReply(peer,Ack,mutex) &&
                syncWait(mutex,100)==Abandoned && syncInfo(mutex,r)==Ok &&
                r.holder==current() && !r.abandoned && syncSignal(mutex)==Ok && awaitGone(peer);
            if (ok) log("SYNC ABANDONED PASS\r\n");
        }
    }
    const uint32_t handles[]={mutex,event,sem,closing};
    for (auto h:handles) if (handleOk(h)) {
        const auto rc=syncClose(h);
        ok=(rc==Ok || (h==closing && rc==NoPeer))&&ok;
    }
    if (handleOk(shm)) ok=(sharedClose(shm)==Ok)&&ok;
    return ipcClose()==Ok && ok;
}
bool startSyncWait() {
    const auto peer=startIpc();
    if (!peer || ipcOpen(os::ipc_demo::Client)!=Ok) return false;
    const bool ok=ipcSend(peer,os::sync_demo::StopWait,0)==Ok && awaitSync(peer);
    return ipcClose()==Ok && ok;
}
bool appResult(uint32_t pid,uint32_t code,uint32_t kind) {
    AppRecord r{};
    return appWait(pid,r,200)==Ok && r.pid==pid && r.launcher==current() &&
        r.state==AppExited && r.exitCode==code && r.exitKind==kind &&
        appInfo(pid,r)==NoPeer && appWait(pid,r,0)==NoPeer;
}
bool libraryChecks() {
    using module::Id;
    LibraryView v{};
    if(invoke(Call::DisplayReceive,0)!=Denied || invoke(Call::DisplayReply,0)!=Denied || libraryOpen(Id::Video,v)!=Denied || libraryOpen(Id::Gui,v,module::Abi+1)!=BadArgument ||
       libraryOpen(Id::Conio,v,module::Abi+1)!=BadArgument || libraryOpen(Id::Gdi,v,module::Abi+1)!=BadArgument ||
       invoke(Call::LibraryOpen,0x10000)!=BadAddress ||
       call(Call::LibraryOpen,LibraryRequest{uint32_t(Id::Conio),module::Abi,0x10000})!=BadAddress)return false;
    library_demo::Client client;
    if(!client.open() || !client.draw())return false;
    MemoryStats before{},after{};
    stats(&before);
    if(libraryOpen(Id::Conio,v)!=Ok || v.base!=client.console.base ||
       v.entry!=client.console.entry || v.users!=client.console.users ||
       call(Call::LibraryInfo,LibraryRequest{uint32_t(Id::Conio),module::Abi,v.entry})!=BadAddress ||
       invoke(Call::Stats,v.base+v.bytes)!=0 || release(reinterpret_cast<void*>(v.base)) ||
       release(reinterpret_cast<void*>(v.base+v.readOnlyBytes)))return false;
    stats(&after);
    if(before.freeKiB!=after.freeKiB || before.blocks!=after.blocks)return false;
    client.conio.gotoxy(10,6);
    const auto isolated=[&]() {
        LibraryView a{},b{},g{},ui{};
        return libraryInfo(Id::Conio,a)==Ok && libraryInfo(Id::Tui,b)==Ok &&
            libraryInfo(Id::Gdi,g)==Ok && g.users==client.graphics.users && g.entry==client.graphics.entry &&
            libraryInfo(Id::Gui,ui)==Ok && ui.users==client.windowWidgets.users && ui.entry==client.windowWidgets.entry &&
            a.users==client.console.users && b.users==client.widgets.users &&
            client.conio.wherex()==10 && client.conio.wherey()==6 && client.draw();
    };
    library_demo::Args args{library_demo::Magic,0};
    auto pid=appLaunch(Id::Probe,&args,sizeof args);
    if(!handleOk(pid) || !appResult(pid,0,AppNormal) || !isolated())return false;
    args.fault=1;pid=appLaunch(Id::Probe,&args,sizeof args);
    if(!handleOk(pid) || !appResult(pid,14,AppFault) || !isolated())return false;
    args.fault=2;pid=appLaunch(Id::Probe,&args,sizeof args);
    if(!handleOk(pid) || !appResult(pid,14,AppFault) || !isolated())return false;
    log("GDI LIBRARY ISOLATION PASS\r\n");
    args.fault=3;pid=appLaunch(Id::Probe,&args,sizeof args);
    if(!handleOk(pid) || !appResult(pid,14,AppFault) || !isolated())return false;
    log("GUI LIBRARY ISOLATION PASS\r\n");
    stats(&after);
    return before.freeKiB==after.freeKiB && before.blocks==after.blocks;
}
bool applicationChecks() {
    using os::module::Id;
    using os::application_demo::WorkerArgs;
    MemoryStats before{},after{}; stats(&before);
    AppRecord r{};
    if (appLaunch(Id::Manager)!=BadArgument || appLaunch(Id::Editor)!=BadArgument || appLaunch(Id::Taskbar)!=BadArgument || appLaunch(Id::DisplayServer)!=BadArgument || appLaunch(Id::WindowManager)!=BadArgument ||
        appLaunch(Id::Video)!=BadArgument || appLaunch(Id::Worker,nullptr,0,2)!=BadArgument ||
        appLaunch(Id::Worker,nullptr,AppMaxArguments+1)!=BadArgument ||
        appLaunch(Id::Worker,reinterpret_cast<const void*>(0x10000),1)!=BadAddress ||
        invoke(Call::AppLaunch,0x10000)!=BadAddress || appWait(current(),r,0)!=NoPeer ||
        appArguments(nullptr,0)!=0) return false;
    WorkerArgs args{4,12,41,0};
    const auto first=appLaunch(Id::Worker,&args,sizeof args);
    args.exitCode=42;
    const auto second=appLaunch(Id::Worker,&args,sizeof args);
    args.exitCode=99; // both copies must remain independent
    if (!handleOk(first) || !handleOk(second) || first==second ||
        appInfo(first,r)!=Ok || r.program!=uint32_t(Id::Worker) ||
        r.launcher!=current() || r.argumentBytes!=sizeof args ||
        appInfo(second,r)!=Ok || r.state!=AppLive ||
        appWait(first,r,0)!=Timeout || appWait(second,r,2)!=Timeout) return false;
    const AppWaitRequest invalid{first,100,0x10000};
    if (call(Call::AppWait,invalid)!=BadAddress ||
        !appResult(first,41,AppNormal) || !appResult(second,42,AppNormal)) return false;
    log("APP COPIED ARGUMENTS PASS\r\n");
    const char path[]="C:\\HELLO.TXT";
    const auto info=appLaunch(Id::FileInfo,path,sizeof path);
    if (!handleOk(info) || !appResult(info,0,AppNormal)) return false;
    const char missing[]="C:\\NOFILE.APP";
    const auto bad=appLaunch(Id::FileInfo,missing,sizeof missing);
    if (!handleOk(bad) || !appResult(bad,uint32_t(Error::notFound),AppNormal)) return false;
    // Fault isolation and exit receipt. PROBE chooses one of the four
    // deliberate user exceptions according to its PID.
    const auto fault=appLaunch(Id::Probe);
    if (!handleOk(fault) || !appResult(fault,(fault&3)<2?14:13,AppFault)) return false;
    args={2,15,43,0};
    const auto detached=appLaunch(Id::Worker,&args,sizeof args);
    if (!handleOk(detached) || appDetach(detached)!=Ok || appWait(detached,r,0)!=Denied ||
        appDetach(detached)!=Denied || !sleep(50) || appInfo(detached,r)!=NoPeer) return false;
    // Keep a completed joinable record until the caller explicitly detaches.
    const auto completed=appLaunch(Id::FileInfo,path,sizeof path);
    if (!handleOk(completed) || !sleep(10) || appInfo(completed,r)!=Ok ||
        r.state!=AppExited || appDetach(completed)!=Ok || appInfo(completed,r)!=NoPeer) return false;
    stats(&after);
    return before.freeKiB==after.freeKiB && before.blocks==after.blocks;
}
bool armOrphan() {
    const os::application_demo::WorkerArgs args{4,20,44,1};
    const auto pid=appLaunch(os::module::Id::Worker,&args,sizeof args);
    return handleOk(pid);
}
// Explicit diagnostic (M), never run on normal boot. The QEMU regression
// uses 8 MiB so the bounded pressure fixture can exhaust contiguous holes.
bool memoryChecks(){
    MemoryStats before{},after{};stats(&before);
    if(before.freeKiB<2048 || before.freeKiB>15872)return false;
    MemoryDetails detail{};
    if(!memoryDetails(detail) || invoke(Call::MemoryDetails,0x10000)!=BadAddress)return false;
    void* small[300]{};bool ok=true;
    for(unsigned i=0;i<300;++i){
        auto* p=static_cast<uint32_t*>(allocate(4096));small[i]=p;
        if(!p || p[0] || p[1023]){ok=false;break;}
        p[0]=i+1;p[1023]=~i;
    }
    for(unsigned i=0;i<300;++i)if(small[i]){
        auto* p=static_cast<uint32_t*>(small[i]);
        if(p[0]!=i+1 || p[1023]!=~i || !release(p))ok=false;
    }
    stats(&after);
    if(!ok || before.blocks!=after.blocks || before.freeKiB!=after.freeKiB)return false;
    log("MEM 300 BLOCKS PASS\r\n");
    constexpr uint32_t Chunk=256*1024,Large=os::memory_demo::Bytes;
    void* holes[64]{};unsigned count=0;
    for(;count<64;++count){holes[count]=allocate(Chunk);if(!holes[count])break;}
    for(unsigned i=0;i<count;i+=2){if(!release(holes[i]))ok=false;holes[i]=nullptr;}
    MemoryStats fragmented{};stats(&fragmented);
    ok=ok && count>=6 && fragmented.largestKiB<Large/1024 && fragmented.freeKiB>=Large/1024+64;
    auto* large=ok?static_cast<uint8_t*>(allocate(Large)):nullptr;
    auto exercise=[&](uint8_t* p){
        if(!p)return false;
        for(uint32_t i=0;i<Large;++i){if(p[i])return false;p[i]=uint8_t((i>>12)^i^0x5a);}
        for(uint32_t i=0;i<Large;++i)if(p[i]!=uint8_t((i>>12)^i^0x5a))return false;
        return true;
    };
    if(large){
        ok=exercise(large) && !release(large+4096) && ok;
        if(!release(large))ok=false;
    }else ok=false;
    stats(&after);ok=ok && after.freeKiB==fragmented.freeKiB && after.blocks==fragmented.blocks;
    if(ok)log("MEM SCATTER HEAP PASS\r\n");
    const uint32_t h=ok?sharedCreate(Large):Unavailable;
    if(h && h<0x80000000u){
        SharedView v{};
        ok=sharedMap(h,SharedReadWrite,v)==Ok && v.bytes==Large && exercise(reinterpret_cast<uint8_t*>(v.address)) && ok;
        if(ok){
            MemoryStats prior{},post{};stats(&prior);
            const os::memory_demo::Args args{os::memory_demo::Magic,Large};
            const auto pid=appLaunch(module::Id::Probe,&args,sizeof args);
            ok=handleOk(pid) && appResult(pid,14,AppFault);
            stats(&post);
            ok=ok && prior.freeKiB==post.freeKiB && prior.blocks==post.blocks;
            if(ok)log("MEM SCATTER FAULT RECLAIM PASS\r\n");
        }
        if(sharedClose(h)!=Ok)ok=false;
    }else ok=false;
    stats(&after);ok=ok && after.freeKiB==fragmented.freeKiB && after.blocks==fragmented.blocks;
    if(ok)log("MEM SCATTER SHARED PASS\r\n");
    // Request exceeds available backing but is within the VA range.
    void* impossible=allocate(before.totalKiB*1024);
    if(impossible){release(impossible);ok=false;}
    stats(&after);ok=ok && after.freeKiB==fragmented.freeKiB && after.blocks==fragmented.blocks;
    for(unsigned i=0;i<count;++i)if(holes[i] && !release(holes[i]))ok=false;
    stats(&after);
    return ok && before.freeKiB==after.freeKiB && before.blocks==after.blocks;
}
void field(int y,const char* text) { call(Call::ConsoleField,FieldRequest{2,y,76,0x17,address(text)}); }
void label(int y,const char* text) { call(Call::VideoText,TextRequest{12,y,0xffffff,address(text)}); }
bool draw(const ::VideoMode& mode,const char* status) {
    if (mode.width) {
        if (call(Call::VideoFill,FillRequest{0,0,int(mode.width),int(mode.height),0x14283d})!=Ok ||
            call(Call::VideoFill,FillRequest{-1,0,2,2,0})!=BadArgument ||
            call(Call::VideoText,TextRequest{12,12,0xffffff,address("SYSTEM CALL MANAGER / RING 3")})!=Ok) return false;
        label(36,status); label(60,"F2: file write test (D:)"); label(80,"F3: run Worker  Esc: return");
        label(100,"F4: IPC test  F5: waiting server  F6: IPC fault test");
        label(120,"F7: shared memory  F8: read-only fault  F9: owner exit");
        label(140,"S: synchronization test  W: blocked server (F10 shutdown)");
        label(160,"A: application launch test  O: launch and exit"); label(180,"L: user library test");
        label(200,"M: memory fragmentation test (8 MiB VM)");
        label(220,"C: clipboard write and exit  V: verify and clear clipboard");
        label(240,"B: Clipboard.lib API and change notifications");
        label(260,"J: FileOps jobs  K: detach  N: resume  R: recursive");
    } else {
        if (call(Call::ConsoleField,FieldRequest{-1,0,1,0x17,address("x")})!=BadArgument) return false;
        for (int y=0;y<25;++y) field(y,"");
        field(1,"SYSTEM CALL MANAGER / RING 3");
        field(4,status); field(7,"F2: file write test (D:)"); field(8,"F3: run Worker  Esc: return");
        field(9,"F4: IPC test  F5: waiting server  F6: IPC fault test");
        field(10,"F7: shared memory  F8: read-only fault  F9: owner exit");
        field(11,"S: synchronization test  W: blocked server (F10 shutdown)");
        field(12,"A: application launch test  O: launch and exit"); field(13,"L: user library test");
        field(14,"M: memory fragmentation test (8 MiB VM)");
        field(15,"C: clipboard write and exit  V: verify and clear clipboard");
        field(16,"B: Clipboard.lib API and change notifications");
        field(17,"J: FileOps jobs  K: detach  N: resume  R: recursive");
    }
    return invoke(Call::Present)==Ok;
}
}
extern "C" void app_main(unsigned) {
    using namespace os::user;
    ::VideoMode mode{};
    const bool valid=invoke(Call::VideoMode,address(&mode))==Ok && checks();
    const char* status=valid ? "Read-only API checks passed." : "API check failed (see COM1).";
    const bool shown=draw(mode,status);
    log(valid&&shown ? "SYSCALL CHECK PASS\r\n" : "SYSCALL CHECK ERROR\r\n");
    log(mode.width ? "SYSCALL GUI READY\r\n" : "SYSCALL TEXT READY\r\n");
    for (;;) {
        Pointer p{};
        const uint32_t key=invoke(Call::InputEvent,address(&p));
        if (key==K_ESC || key==K_F10) { invoke(Call::Exit,key==K_F10?1:0); for (;;) {} }
        if (key==K_F2) {
            bool ok=writeChecks();
            status=ok ? "Write / copy / remove test passed." : "Write test unavailable or failed.";
            log(ok?"SYSCALL WRITE PASS\r\n":"SYSCALL WRITE ERROR\r\n");
            draw(mode,status);
        } else if (key==K_F3) {
            const bool ok=invoke(Call::TaskStart,uint32_t(os::module::Id::Worker))==Ok;
            log(ok?"SYSCALL TASK START PASS\r\n":"SYSCALL TASK START ERROR\r\n");
            draw(mode,ok?"Worker started.":"Cannot start Worker.");
        } else if (key==K_F4 || key==K_F6) {
            const bool fault=key==K_F6;
            const bool ok=ipcChecks(fault);
            log(fault ? (ok?"IPC FAULT PASS\r\n":"IPC FAULT ERROR\r\n") :
                (ok?"IPC CHECK PASS\r\n":"IPC CHECK ERROR\r\n"));
            draw(mode,ok?(fault?"IPC fault cleanup passed.":"IPC message exchange passed."):"IPC test failed.");
        } else if (key==K_F5) {
            const auto peer=startIpc();
            bool blocked=false;
            if (peer) for (unsigned i=0;i<100;++i) {
                if (waitingIpc(peer)) { blocked=true; break; }
                if (!sleep(1)) break;
            }
            log(blocked?"IPC WAITING SERVER PASS\r\n":"IPC WAITING SERVER ERROR\r\n");
            draw(mode,blocked?"IPC service started; waiting for messages.":"Cannot start IPC service.");
        } else if(key=='d' || key=='D'){ const bool ok=deviceChecks();log(ok?"DEVICE API PASS\r\n":"DEVICE API ERROR\r\n");draw(mode,ok?"Device inventory verified.":"Device inventory test failed."); } else if(key=='k' || key=='K'){
            if(os::fileops_demo::detach()){log("FILEOPS DETACHED QUEUED\r\n");os::user::exit();}
            log("FILEOPS DETACH ERROR\r\n");draw(mode,"FileOps detach failed.");
        } else if(key=='n' || key=='N'){
            const bool ok=os::fileops_demo::recover();log(ok?"FILEOPS DETACHED PASS\r\n":"FILEOPS DETACHED ERROR\r\n");
            draw(mode,ok?"Detached file job verified.":"Detached file job failed.");
        } else if(key=='g' || key=='G'){
            const bool ok=os::recycle_demo::run();log(ok?"RECYCLE FIXTURE PASS\r\n":"RECYCLE FIXTURE ERROR\r\n");draw(mode,ok?"Recycle checks passed.":"Recycle checks failed.");
        } else if(key=='h' || key=='H'){
            const bool ok=os::history_demo::run();log(ok?"HISTORY FIXTURE PASS\r\n":"HISTORY FIXTURE ERROR\r\n");draw(mode,ok?"Undo/Redo checks passed.":"Undo/Redo checks failed.");
        } else if(key=='y' || key=='Y'){
            const bool ok=os::fileops_demo::transferUiPrepare();log(ok?"TRANSFER FIXTURE PASS\r\n":"TRANSFER FIXTURE ERROR\r\n");draw(mode,ok?"Transfer UI fixture ready.":"Transfer UI fixture failed.");
        } else if(key=='z' || key=='Z'){
            const bool ok=os::fileops_demo::transferUiVerify();log(ok?"TRANSFER VERIFY PASS\r\n":"TRANSFER VERIFY ERROR\r\n");draw(mode,ok?"Transfer UI results verified.":"Transfer UI verification failed.");
        } else if(key=='r' || key=='R'){
            const bool ok=os::fileops_demo::recursive();
            log(ok?"FILEOPS RECURSIVE PASS\r\n":"FILEOPS RECURSIVE ERROR\r\n");
            draw(mode,ok?"Recursive file operations passed.":"Recursive file operations failed.");
        } else if(key=='j' || key=='J'){
            const bool ok=os::fileops_demo::run();
            log(ok?"FILEOPS CHECK PASS\r\n":"FILEOPS CHECK ERROR\r\n");
            draw(mode,ok?"File Operations Manager passed.":"File Operations Manager failed.");
        } else if(key=='b' || key=='B'){
            const bool ok=os::clipboard_library_demo::run(waitingIpc);
            log(ok?"CLIP LIB CHECK PASS\r\n":"CLIP LIB CHECK ERROR\r\n");
            draw(mode,ok?"Clipboard.lib API and notifications passed.":"Clipboard.lib test failed.");
        } else if(key=='c' || key=='C'){
            if(os::clipboard_demo::writer()){log("CLIP WRITER PASS\r\n");os::user::exit();}
            log("CLIP WRITER ERROR\r\n");
            draw(mode,"Clipboard write failed.");
        } else if(key=='v' || key=='V'){
            const bool ok=os::clipboard_demo::reader();
            log(ok?"CLIP READER PASS\r\n":"CLIP READER ERROR\r\n");
            draw(mode,ok?"Clipboard snapshot, cut metadata and clear passed.":"Clipboard test failed.");
        } else if(key=='m' || key=='M'){
            const bool ok=memoryChecks();
            log(ok?"MEM PRESSURE PASS\r\n":"MEM PRESSURE ERROR\r\n");
            draw(mode,ok?"Memory fragmentation / cleanup passed.":"Memory pressure test failed or requires 8 MiB VM.");
        } else if (key=='l' || key=='L') {
            const bool ok=libraryChecks();
            log(ok?"LIB CHECK PASS\r\n":"LIB CHECK ERROR\r\n");
            draw(mode,ok?"Library isolation and protection passed.":"Library test failed.");
        } else if (key=='a' || key=='A') {
            const bool ok=applicationChecks();
            log(ok?"APP CHECK PASS\r\n":"APP CHECK ERROR\r\n");
            draw(mode,ok?"Application lifecycle checks passed.":"Application test failed.");
        } else if (key=='o' || key=='O') {
            if (armOrphan()) { log("APP ORPHAN ARMED\r\n"); invoke(Call::Exit); for (;;) {} }
            log("APP ORPHAN ERROR\r\n");
            draw(mode,"Cannot launch independent application.");
        } else if (key=='s' || key=='S') {
            const bool ok=syncChecks();
            log(ok?"SYNC CHECK PASS\r\n":"SYNC CHECK ERROR\r\n");
            draw(mode,ok?"Synchronization checks passed.":"Synchronization test failed.");
        } else if (key=='w' || key=='W') {
            const bool ok=startSyncWait();
            log(ok?"SYNC WAITING SERVER PASS\r\n":"SYNC WAITING SERVER ERROR\r\n");
            draw(mode,ok?"Sync service blocked; F10 shuts down.":"Cannot start waiting service.");
        } else if (key==K_F7 || key==K_F8 || key==K_F9) {
            const bool fault=key==K_F8,ownerExit=key==K_F9;
            const bool ok=sharedChecks(fault,ownerExit);
            if (ownerExit && ok) {
                log("SHM OWNER EXIT ARMED\r\n");
                invoke(Call::Exit); for (;;) {}
            }
            log(fault?(ok?"SHM FAULT PASS\r\n":"SHM FAULT ERROR\r\n"):
                (ok?"SHM CHECK PASS\r\n":"SHM CHECK ERROR\r\n"));
            draw(mode,ok?(fault?"Read-only protection passed.":"Shared memory exchange passed."):"Shared memory test failed.");
        }
    }
}
