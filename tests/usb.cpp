#include "core/usb_controller.hpp"
#include "core/usb_hub.hpp"
#include "core/usb_hid.hpp"
#include "core/usb_mass_storage.hpp"
#include "core/driver_manager.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"usb.cpp:%d %s\n",__LINE__,#x);return 1;}}while(0)
using namespace os;
static unsigned allocations=0,releases=0;
static bool oom=false;
static void* alloc(uint32_t n){if(oom)return nullptr;auto* p=std::malloc(n);if(p)++allocations;return p;}
static void release(void* p){if(p){++releases;std::free(p);}}
struct Mock{
    uint32_t cookie=0,ports=4,opened=0,stops=0,lastAccess=2;bool failStop=false;
    std::map<uint32_t,UsbCompletion> transfers;
};
static Mock& m(void* p){return *static_cast<Mock*>(p);}
static UsbHcdOps ops{
    OS_USB_HOST_ABI,sizeof(UsbHcdOps),
    [](void*,uint32_t port,UsbPortStatus* out)->uint32_t{*out={USB_PORT_CONNECTED|USB_PORT_ENABLED,0,uint32_t(port==1?USB_FULL:USB_HIGH)};return USB_OK;},
    [](void*,uint32_t,uint32_t)->uint32_t{return USB_OK;},
    [](void* p,const UsbDeviceConfig*,uint32_t* out)->uint32_t{++m(p).opened;*out=++m(p).cookie;return USB_OK;},
    [](void*,uint32_t)->uint32_t{return USB_OK;},
    [](void* p,uint32_t)->uint32_t{--m(p).opened;return USB_OK;},
    [](void* p,uint32_t,const UsbEndpointConfig*,uint32_t* out)->uint32_t{*out=++m(p).cookie;return USB_OK;},
    [](void*,uint32_t)->uint32_t{return USB_OK;},
    [](void*,uint32_t)->uint32_t{return USB_OK;},
    [](void* p,uint32_t,uint32_t ticket,const UsbTransfer* t)->uint32_t{m(p).transfers[ticket]={USB_PENDING,t->bytes};return USB_OK;},
    [](void* p,uint32_t ticket)->uint32_t{m(p).transfers[ticket]={USB_CANCELLED,0};return USB_OK;},
    [](void* p,uint32_t ticket,UsbCompletion* out)->uint32_t{
        auto& t=m(p).transfers;auto i=t.find(ticket);if(i==t.end())return USB_INVALID;
        if(i->second.status==USB_PENDING)return USB_PENDING;*out=i->second;t.erase(i);return USB_OK;
    },
    [](void* p,uint32_t access)->uint32_t{++m(p).stops;m(p).lastAccess=access;if(m(p).failStop)return USB_BUSY;m(p).transfers.clear();m(p).opened=0;return USB_OK;},
    [](void*,uint32_t,uint32_t,uint32_t,uint32_t)->uint32_t{return USB_OK;}
};
int main(){
    using namespace usb::msc;
    uint8_t storage[]={9,2,32,0,1,1,0,0x80,50,9,4,2,0,2,8,6,0x50,0,7,5,0x81,2,64,0,0,7,5,0x02,2,64,0,0};
    Interface ms{};CHECK(interface(storage,sizeof storage,USB_FULL,ms)&&ms.number==2&&ms.in.number==1&&ms.out.number==2);
    CHECK(!interface(storage,sizeof storage-1,USB_FULL,ms));
    storage[16]=0x62;CHECK(!interface(storage,sizeof storage,USB_FULL,ms));storage[16]=0x50;
    uint8_t cdb[16]{},command[31]{},statusBytes[13]{};uint32_t residue=0;uint8_t botStatus=0;
    CHECK(rw(cdb,false,0x12345678,8)==10&&cdb[0]==0x28&&be32(cdb+2)==0x12345678&&cdb[8]==8);
    CHECK(rw(cdb,true,0xffffffffull,2)==16&&cdb[0]==0x8a&&be32(cdb+6)==0xffffffff);
    CHECK(cbw(command,17,1024,false,0,cdb,16)&&le32(command)==0x43425355&&le32(command+4)==17&&command[14]==16);
    putLE(statusBytes,0x53425355);putLE(statusBytes+4,17);putLE(statusBytes+8,128);
    CHECK(csw(statusBytes,13,17,1024,residue,botStatus)&&residue==128&&botStatus==0);
    CHECK(!csw(statusBytes,13,18,1024,residue,botStatus)&&!csw(statusBytes,12,17,1024,residue,botStatus));
    CHECK(!csw(statusBytes,13,17,64,residue,botStatus));
    uint8_t cap[12]{};putBE(cap,0x100000000ull,8);putBE(cap+8,512,4);uint64_t sectors;uint32_t size;
    CHECK(capacity(cap,true,sectors,size)&&sectors==0x100000001ull&&size==512);
    // Descriptor walking preserves separate boot interfaces in a composite device.
    uint8_t composite[]={9,2,41,0,2,1,0,0x80,50,9,4,0,0,1,3,1,1,0,7,5,0x81,3,8,0,10,9,4,1,0,1,3,1,2,0,7,5,0x82,3,4,0,10};
    uint32_t pos=0;usb::hid::Interface iface{};
    CHECK(usb::hid::nextInterface(composite,sizeof composite,pos,iface)&&iface.protocol==1&&iface.endpoint==1);
    CHECK(usb::hid::nextInterface(composite,sizeof composite,pos,iface)&&iface.protocol==2&&iface.number==1);
    CHECK(!usb::hid::nextInterface(composite,sizeof composite,pos,iface));
    pos=0;composite[9]=0;CHECK(!usb::hid::nextInterface(composite,sizeof composite,pos,iface));
    usb::hid::Input input;usb::hid::State k1{},k2{},m1{},m2{};Pointer pointer{};
    uint8_t a[8]={0,0,4};CHECK(input.keyboard(k1,a,8,0)&&input.poll(&pointer)=='a');
    CHECK(input.keyboard(k1,a,8,1)&&!input.ready());input.tick(k1,50);CHECK(input.poll(&pointer)=='a');
    uint8_t error[8]={0,0,1};CHECK(!input.keyboard(k1,error,8,51)&&!input.ready());
    uint8_t releaseKeys[8]={};CHECK(input.keyboard(k1,releaseKeys,8,52));input.tick(k1,60);CHECK(!input.ready());
    uint8_t chord[8]={1,0,6};CHECK(input.keyboard(k2,chord,8,61)&&input.poll(&pointer)==K_COPY);
    input.attach(2);input.attach(2);uint8_t mouse[4]={1,255,5,1};input.relative(m1,1,-1,5,1);
    CHECK(input.poll(&pointer)==K_POINTER&&pointer.dx==-1&&pointer.dy==5&&pointer.buttons==(1|PointerCtrl));CHECK(input.poll(&pointer)==K_SCROLL_UP);
    uint8_t otherMouse[3]={1,0,0};CHECK(input.pointer(m2,otherMouse,3)&&!input.ready());input.detach(m1,2);CHECK(!input.ready()&&input.mouse());
    input.detach(k2,1);input.detach(m2,2);CHECK(input.poll(&pointer)==K_POINTER&&!pointer.buttons&&!input.mouse());
    CHECK(!input.pointer(m2,mouse,2));
    const uint8_t md[]={0x05,1,0x09,2,0xa1,1,0x09,1,0xa1,0,0x05,9,0x19,1,0x29,3,0x15,0,0x25,1,0x75,1,0x95,3,0x81,2,0x75,5,0x95,1,0x81,1,
        0x05,1,0x09,0x30,0x09,0x31,0x09,0x38,0x15,0x81,0x25,0x7f,0x75,8,0x95,3,0x81,6,0xc0,0xc0};
    usb::hid::MouseLayout layout{};unsigned bs=0;int x=0,y=0,z=0;
    CHECK(usb::hid::mouseLayout(md,sizeof md,layout)&&layout.bytes==4&&layout.wheel.size==8);
    CHECK(usb::hid::mouseReport(layout,mouse,4,bs,x,y,z)&&bs==1&&x==-1&&y==5&&z==1);
    CHECK(!usb::hid::mouseReport(layout,mouse,3,bs,x,y,z)&&!usb::hid::mouseLayout(md,sizeof md-1,layout));    usb::Identity info{};
    uint8_t deviceDesc[18]={18,1,0,2,0,0,0,64,0x34,0x12,0x78,0x56,0,1,0,0,0,1};
    CHECK(usb::identity(deviceDesc,18,info)&&info.vid==0x1234&&info.pid==0x5678);
    CHECK(!usb::identity(deviceDesc,17,info));
    uint8_t config[]={9,2,18,0,1,1,0,0x80,50,9,4,0,0,0,3,1,2,0};
    CHECK(usb::configuration(config,sizeof config,info)&&info.cls==3&&info.protocol==2);
    config[9]=0;CHECK(!usb::configuration(config,sizeof config,info));config[9]=9;
    uint8_t hdesc[]={11,0x29,8,0,0,10,0,0,0,0,0};usb::HubDescriptor hd{};
    CHECK(usb::hubDescriptor(hdesc,sizeof hdesc,false,hd)&&hd.ports==8&&hd.powerDelay==20);
    hdesc[0]=10;CHECK(usb::hubDescriptor(hdesc,10,false,hd));
    hdesc[0]=9;CHECK(!usb::hubDescriptor(hdesc,sizeof hdesc,false,hd));
    uint8_t st[]={3,2,1,0};auto ps=usb::decodePort(st,false);CHECK(ps.speed==USB_LOW&&ps.change==1);
    static_assert(OS_DEVICES_BASE_BYTES==offsetof(Devices,usb),"legacy prefix unchanged");
    Devices old{};old.abi=OS_MODULE_ABI;old.bytes=OS_DEVICES_BASE_BYTES;
    CHECK(accepts_devices(&old)&&!devices_usb(&old));
    uint32_t types[]={USB_HC_UHCI,USB_HC_OHCI,USB_HC_EHCI,USB_HC_XHCI};
    device::Record r{};r.bus=device::Pci;r.kind=device::Usb;r.barCount=6;
    for(unsigned i=0;i<4;++i){
        r.pciClass=0x0c030001+i*0x1000;r.bars[0]=0xf0000000;r.bars[4]=0xc021;
        usb::Registers reg{};CHECK(usb_pci_type(r.pciClass)==types[i]&&usb::registers(r,reg));
        CHECK(reg.type==types[i]&&reg.slot==(i?0:4)&&reg.kind==(i?resource::Mmio:resource::Io));
    }
    r.bars[0]=4;r.bars[1]=1;usb::Registers reg{};CHECK(usb::registers(r,reg)&&reg.base==0x100000000ull);
    r.barCount=1;CHECK(!usb::registers(r,reg));r.barCount=6;r.bars[0]=1;CHECK(!usb::registers(r,reg));
    CHECK(!usb_pci_type(0x02003000)&&!usb_pci_type(0x0c038000));
    r.id=500;r.bars[0]=0xf0000000;r.flags=device::PciMemoryDecode;
    resource::Ledger ledger;
    CHECK(ledger.observe({r.id,resource::Mmio,resource::Firmware|resource::Estimated,0,0xf0000000,4096},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.remove(r.id);
    CHECK(ledger.claim({r.id,resource::Mmio,resource::Assigned,0,0xf0001000,4096},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.remove(r.id);
    CHECK(ledger.claim({r.id,resource::Mmio,resource::Assigned,0,0xf0000000,4096},alloc,release));
    CHECK(usb::resourceReady(r,ledger));r.flags=0;CHECK(!usb::resourceReady(r,ledger));r.flags=device::PciMemoryDecode;
    CHECK(ledger.observe({501,resource::Mmio,resource::Firmware,0,0xf0000000,4096},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.clear(release);
    r.pciClass=0x0c030001;r.bars[4]=0xc021;r.flags=device::PciIoDecode;
    CHECK(ledger.claim({r.id,resource::Io,resource::Assigned,4,0xc020,16},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.remove(r.id);
    CHECK(ledger.claim({r.id,resource::Io,resource::Assigned,4,0xc020,32},alloc,release));
    CHECK(usb::resourceReady(r,ledger));ledger.clear(release);
    r.pciClass=0x0c031001;r.bars[0]=0xfebf1000;r.flags=device::PciMemoryDecode;
    CHECK(ledger.claim({r.id,resource::Mmio,resource::Assigned,0,0xfebf1000,128},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.remove(r.id);
    CHECK(ledger.observe({r.id,resource::Mmio,resource::Firmware|resource::Estimated,0,0xfebf1000,4096},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));
    CHECK(ledger.refine({r.id,resource::Mmio,resource::Firmware,0,0xfebf1000,256}));
    CHECK(usb::resourceReady(r,ledger));ledger.clear(release);
    r.pciClass=0x0c032001;r.bars[0]=0xfebf1000;r.flags=device::PciMemoryDecode;
    CHECK(ledger.claim({r.id,resource::Mmio,resource::Assigned,0,0xfebf1000,128},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.remove(r.id);
    CHECK(ledger.observe({r.id,resource::Mmio,resource::Firmware|resource::Estimated,0,0xfebf1000,4096},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));
    CHECK(ledger.refine({r.id,resource::Mmio,resource::Firmware,0,0xfebf1000,4096}));
    CHECK(usb::resourceReady(r,ledger));ledger.clear(release);
    r.pciClass=0x0c033001;r.bars[0]=0xfebf0004;r.bars[1]=0;r.flags=device::PciMemoryDecode;
    CHECK(ledger.claim({r.id,resource::Mmio,resource::Assigned,0,0xfebf0000,256},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.remove(r.id);
    CHECK(ledger.claim({r.id,resource::Mmio,resource::Assigned,0,0xfebf0000,16384},alloc,release));
    CHECK(usb::resourceReady(r,ledger));ledger.clear(release);
    r.bars[1]=1;
    CHECK(ledger.claim({r.id,resource::Mmio,resource::Assigned,0,0x1febf0000ull,16384},alloc,release));
    CHECK(!usb::resourceReady(r,ledger));ledger.clear(release);r.bars[1]=0;
    driver::Spec match{module::Id::Network,device::Usb,driver::PciMatch|driver::PciClassMatch,0x0c0330,0,0,0};
    CHECK(driver::matches(match,r));r.pciClass=0x0c032001;CHECK(!driver::matches(match,r));

    usb::Manager hub;hub.init(alloc,release);Mock mock[4]{};uint32_t hosts[4]{};
    for(unsigned i=0;i<4;++i){
        UsbHostCaps caps{types[i],4,uint32_t(i<2?USB_LOW|USB_FULL:i==2?USB_FULL|USB_HIGH:USB_FULL|USB_HIGH|USB_SUPER),4096};
        CHECK(hub.bind(100+i,types[i],caps,ops,&mock[i],hosts[i])==USB_OK&&hub.bound(100+i));
        uint32_t h;CHECK(hub.bind(100+i,types[i],caps,ops,&mock[i],h)==USB_BUSY);
    }
    UsbPortStatus status{};CHECK(hub.portStatus(hosts[0],1,status)==USB_OK&&status.speed==USB_FULL);
    CHECK(hub.portStatus(hosts[0],0,status)==USB_INVALID&&hub.portStatus(hosts[0],5,status)==USB_INVALID);
    CHECK(hub.portCommand(hosts[3],1,USB_PORT_RESET)==USB_OK&&hub.portCommand(hosts[3],1,99)==USB_INVALID);
    uint32_t d=0,e=0,j=0,other=0;
    // Simultaneous jobs on all four controller backends, independent handles.
    uint32_t devs[4]{},eps[4]{},tickets[4]{};uint8_t buffers[4][16]{};
    for(unsigned i=0;i<4;++i){
        const uint32_t sp=i==3?USB_SUPER:i==2?USB_HIGH:USB_FULL;
        CHECK(hub.openDevice(hosts[i],{0,2,sp,i==3?512u:64u},devs[i])==USB_OK);
        CHECK(hub.addressDevice(devs[i])==USB_OK);
        CHECK(hub.openEndpoint(devs[i],{2,USB_IN,USB_INTERRUPT,16,1,0,0},eps[i])==USB_OK);
        UsbTransfer tr{buffers[i],16,100,USB_IN,{}};
        CHECK(hub.submit(eps[i],tr,tickets[i])==USB_OK);
    }
    CHECK(hub.cancel(tickets[1])==USB_OK);
    mock[0].transfers[tickets[0]]={USB_OK,7};
    mock[2].transfers[tickets[2]]={USB_TIMEOUT,0};
    mock[3].transfers[tickets[3]]={USB_OK,16};
    for(unsigned i=0;i<4;++i){
        UsbCompletion done{};CHECK(hub.result(tickets[i],done)==USB_OK&&
            done.status==(i==1?USB_CANCELLED:i==2?USB_TIMEOUT:USB_OK));
        if(i==0)CHECK(done.actual==7);
        CHECK(hub.closeEndpoint(eps[i])==USB_OK&&hub.closeDevice(devs[i])==USB_OK);
    }
    CHECK(hub.openDevice(hosts[0],{0,1,USB_HIGH,64},d)==USB_INVALID);
    oom=true;CHECK(hub.openDevice(hosts[0],{0,1,USB_FULL,64},d)==USB_NO_MEMORY&&mock[0].opened==0);oom=false;
    CHECK(hub.openDevice(hosts[0],{0,1,USB_FULL,64},d)==USB_OK);
    CHECK(hub.openDevice(hosts[0],{0,1,USB_FULL,64},other)==USB_BUSY);
    CHECK(hub.openEndpoint(d,{1,USB_IN,USB_BULK,64,0,0,0},e)==USB_INVALID);
    CHECK(hub.openEndpoint(d,{0,USB_OUT,USB_CONTROL,64,0,0,0},e)==USB_OK);
    uint8_t data[64]{};UsbTransfer t{data,18,200,USB_IN,{0x80,6,0,1,0,0,18,0}};
    CHECK(hub.submit(e,t,j)==USB_OK);
    UsbCompletion result{};CHECK(hub.result(j,result)==USB_PENDING&&hub.closeEndpoint(e)==USB_BUSY&&hub.resetEndpoint(e)==USB_BUSY);
    mock[0].transfers[j]={USB_OK,18};CHECK(hub.result(j,result)==USB_OK&&result.status==USB_OK&&result.actual==18);
    CHECK(hub.result(j,result)==USB_INVALID&&hub.resetEndpoint(e)==USB_OK);
    t.setup[6]=17;CHECK(hub.submit(e,t,j)==USB_INVALID);
    CHECK(hub.addressDevice(d)==USB_OK&&hub.closeDevice(d)==USB_BUSY);
    CHECK(hub.closeEndpoint(e)==USB_OK);
    CHECK(hub.openEndpoint(d,{1,USB_IN,USB_ISOCHRONOUS,64,1,0,0},e)==USB_UNSUPPORTED);
    CHECK(hub.openEndpoint(d,{1,USB_IN,USB_BULK,64,0,0,0},e)==USB_OK);
    t={data,64,200,USB_OUT,{}};CHECK(hub.submit(e,t,j)==USB_INVALID);t.direction=USB_IN;
    oom=true;CHECK(hub.submit(e,t,j)==USB_NO_MEMORY);oom=false;
    CHECK(hub.submit(e,t,j)==USB_OK&&hub.cancel(j)==USB_OK&&hub.result(j,result)==USB_OK&&result.status==USB_CANCELLED);
    CHECK(hub.submit(e,t,j)==USB_OK);mock[0].transfers[j]={USB_OK,65};
    CHECK(hub.result(j,result)==USB_OK&&result.status==USB_IO_ERROR);
    CHECK(hub.openDevice(hosts[1],{d,1,USB_FULL,64},other)==USB_INVALID);
    CHECK(hub.openDevice(hosts[0],{d,1,USB_FULL,64},other)==USB_INVALID);
    CHECK(hub.configureHub(d,0,0,0)==USB_INVALID);
    CHECK(hub.configureHub(d,4,0,0)==USB_OK&&hub.configureHub(d,4,0,0)==USB_BUSY);
    CHECK(hub.openDevice(hosts[0],{d,5,USB_FULL,64},other)==USB_INVALID);
    CHECK(hub.openDevice(hosts[0],{d,1,USB_FULL,64},other)==USB_OK&&hub.closeDevice(d)==USB_BUSY);
    CHECK(hub.closeDevice(other)==USB_OK);
    CHECK(hub.submit(e,t,j)==USB_OK);
    mock[0].failStop=true;CHECK(hub.detachId(100,false)==USB_BUSY&&hub.owns(100)&&!hub.bound(100));
    CHECK(hub.result(j,result)==USB_BUSY&&hub.portStatus(hosts[0],1,status)==USB_NO_DEVICE);
    mock[0].failStop=false;CHECK(hub.unbind(hosts[0])==USB_OK&&mock[0].lastAccess==0);
    CHECK(hub.result(j,result)==USB_OK&&result.status==USB_DISCONNECTED&&hub.closeEndpoint(e)==USB_NO_DEVICE);
    // Reuse PCI location but never recycle a stale handle.
    UsbHostCaps caps{USB_HC_UHCI,2,USB_LOW|USB_FULL,4096};
    CHECK(hub.bind(100,USB_HC_UHCI,caps,ops,&mock[0],other)==USB_OK&&other!=hosts[0]);
    for(unsigned i=0;i<80;++i){uint32_t h;CHECK(hub.bind(1000+i,USB_HC_UHCI,caps,ops,&mock[0],h)==USB_OK);}
    CHECK(hub.clear()&&allocations==releases);
    std::puts("PASS USB host API: PCI HCI types/BAR64, driver extension, topology, transfer/cancel, unplug, quarantine, OOM and cleanup");
    return 0;
}
