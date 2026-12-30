#pragma once
#include "core/usb_host.h"
#include "core/device_inventory.hpp"
#include "core/hardware_resources.hpp"

namespace os::usb {
// PCI discovery never sizes BARs or changes the command register.
struct Registers {uint32_t type,slot,kind;uint64_t base;};
inline bool registers(const device::Record& r,Registers& out){
    out={};if(r.bus!=device::Pci)return false;
    const auto type=usb_pci_type(r.pciClass);if(!type)return false;
    const unsigned slot=type==USB_HC_UHCI?4:0;
    if(slot>=r.barCount||slot>=6)return false;
    const auto raw=r.bars[slot];if(!raw||raw==UINT32_MAX)return false;
    if(type==USB_HC_UHCI){
        if(!(raw&1)||!(raw&~3u)||(raw&~3u)>=0x10000u)return false;
        out={type,slot,resource::Io,raw&~3u};return true;
    }
    if(raw&1||((raw&6)!=0&&(raw&6)!=4))return false;
    uint64_t base=raw&~15u;
    if((raw&6)==4){if(slot+1>=r.barCount||slot+1>=6)return false;base|=uint64_t(r.bars[slot+1])<<32;}
    if(!base)return false;
    out={type,slot,resource::Mmio,base};return true;
}
inline bool resourceReady(const device::Record& r,const resource::Ledger& ledger){
    Registers reg{};if(!registers(r,reg)||!(r.flags&(reg.kind==resource::Io?device::PciIoDecode:device::PciMemoryDecode))||
       !ledger.usable(r.id,reg.kind,reg.slot))return false;
    for(uint32_t i=0;i<ledger.catalog().count;++i){resource::Record item{};
        if(ledger.read(i,item)&&item.owner==r.id&&item.kind==reg.kind&&item.slot==reg.slot)
            return item.base==reg.base&&(reg.type!=USB_HC_UHCI||(item.size==32&&!(reg.base&31)))&&((reg.type!=USB_HC_OHCI&&reg.type!=USB_HC_EHCI&&reg.type!=USB_HC_XHCI)||(reg.base<=UINT32_MAX&&item.size>=(reg.type==USB_HC_XHCI?4096u:256u)&&!(item.size&(item.size-1))&&!(reg.base&(item.size-1))))&&!(item.flags&(resource::Conflict|resource::Estimated|resource::Hint));
    }
    return false;
}
inline bool speed(uint32_t s){return s&&!(s&(s-1))&&s<=USB_SUPER_PLUS;}
inline bool validCaps(const UsbHostCaps& c){
    const uint32_t speeds=c.type==USB_HC_UHCI||c.type==USB_HC_OHCI?USB_LOW|USB_FULL:
        c.type==USB_HC_EHCI?USB_LOW|USB_FULL|USB_HIGH:
        c.type==USB_HC_XHCI?USB_LOW|USB_FULL|USB_HIGH|USB_SUPER|USB_SUPER_PLUS:0;
    return speeds&&c.ports&&c.ports<=255&&c.speeds&&!(c.speeds&~speeds)&&c.maxTransfer;
}
inline bool validOps(const UsbHcdOps& o){
    return o.abi==OS_USB_HOST_ABI&&o.bytes==sizeof(o)&&o.portStatus&&o.portCommand&&o.openDevice&&
        o.addressDevice&&o.closeDevice&&o.openEndpoint&&o.closeEndpoint&&o.resetEndpoint&&o.submit&&o.cancel&&o.result&&o.stop&&o.configureHub;
}
// Serialized kernel/scheduler context only. Interrupt handlers collect HCD
// events locally; no registry allocation or class callbacks from an IRQ.
class Manager {
    struct Host {Host* next;uint32_t handle,id;UsbHostCaps caps;UsbHcdOps ops;void* ctx;bool stopped,accessible;};
    struct Device {Device* next;Host* host;uint32_t handle,cookie,parent,port,speed;bool addressed;uint32_t hubPorts;};
    struct Endpoint {Endpoint* next;Device* dev;uint32_t handle,cookie;UsbEndpointConfig config;};
    struct Job {Job* next;Host* host;Endpoint* endpoint;uint32_t ticket,bytes;bool disconnected;};
    Host* hosts=nullptr;Device* devices=nullptr;Endpoint* endpoints=nullptr;Job* jobs=nullptr;
    uint32_t serial=0;
    void* (*allocate)(uint32_t)=nullptr;void (*release)(void*)=nullptr;
    uint32_t token(){return serial==UINT32_MAX?0:++serial;}
    template<class T> T* make(){return allocate?static_cast<T*>(allocate(sizeof(T))):nullptr;}
    template<class T> void erase(T*& head,T* node){
        for(T** p=&head;*p;p=&(*p)->next)if(*p==node){*p=node->next;release(node);return;}
    }
    Host* host(uint32_t h){for(auto* p=hosts;p;p=p->next)if(p->handle==h&&!p->stopped)return p;return nullptr;}
    Device* dev(uint32_t h){for(auto* p=devices;p;p=p->next)if(p->handle==h&&!p->host->stopped)return p;return nullptr;}
    Endpoint* ep(uint32_t h){for(auto* p=endpoints;p;p=p->next)if(p->handle==h&&!p->dev->host->stopped)return p;return nullptr;}
    Job* job(uint32_t h){for(auto* p=jobs;p;p=p->next)if(p->ticket==h)return p;return nullptr;}
    uint32_t stop(Host* h,bool accessible){
        // Quarantine immediately. Failure must not free live DMA buffers.
        h->stopped=true;h->accessible=h->accessible&&accessible;
        const auto rc=h->ops.stop(h->ctx,h->accessible?1u:0u);if(rc!=USB_OK)return rc;
        for(auto* j=jobs;j;j=j->next)if(j->host==h){j->host=nullptr;j->endpoint=nullptr;j->disconnected=true;}
        for(auto* p=endpoints;p;){auto* next=p->next;if(p->dev->host==h)erase(endpoints,p);p=next;}
        for(auto* p=devices;p;){auto* next=p->next;if(p->host==h)erase(devices,p);p=next;}
        erase(hosts,h);return USB_OK;
    }
public:
    void init(void*(*a)(uint32_t),void(*f)(void*)){allocate=a;release=f;}
    void quarantine(uint32_t id){for(auto* p=hosts;p;p=p->next)if(p->id==id){p->stopped=true;p->accessible=false;}}
    bool owns(uint32_t id)const{for(auto* p=hosts;p;p=p->next)if(p->id==id)return true;return false;}
    uint32_t handleForId(uint32_t id)const{for(auto* p=hosts;p;p=p->next)if(p->id==id&&!p->stopped)return p->handle;return 0;}
    uint32_t portsForId(uint32_t id)const{for(auto* p=hosts;p;p=p->next)if(p->id==id&&!p->stopped)return p->caps.ports;return 0;}
    bool bound(uint32_t id)const{for(auto* p=hosts;p;p=p->next)if(p->id==id&&!p->stopped)return true;return false;}
    uint32_t bind(uint32_t id,uint32_t type,const UsbHostCaps& c,const UsbHcdOps& o,void* ctx,uint32_t& out){
        out=0;if(!id||type!=c.type||!validCaps(c)||!validOps(o))return USB_INVALID;
        for(auto* p=hosts;p;p=p->next)if(p->id==id)return USB_BUSY;
        auto* p=make<Host>();if(!p)return USB_NO_MEMORY;const auto h=token();if(!h){release(p);return USB_NO_MEMORY;}
        *p={hosts,h,id,c,o,ctx,false,true};hosts=p;out=h;return USB_OK;
    }
    uint32_t detachId(uint32_t id,bool accessible){for(auto* h=hosts;h;h=h->next)if(h->id==id)return stop(h,accessible);return USB_NO_DEVICE;}
    uint32_t idForHandle(uint32_t h)const{for(auto* p=hosts;p;p=p->next)if(p->handle==h)return p->id;return 0;}
    uint32_t unbind(uint32_t h){for(auto* p=hosts;p;p=p->next)if(p->handle==h)return stop(p,true);return USB_NO_DEVICE;}
    uint32_t portStatus(uint32_t h,uint32_t port,UsbPortStatus& out){
        auto* p=host(h);out={};if(!p)return USB_NO_DEVICE;if(!port||port>p->caps.ports)return USB_INVALID;
        return p->ops.portStatus(p->ctx,port,&out);
    }
    uint32_t portCommand(uint32_t h,uint32_t port,uint32_t cmd){
        auto* p=host(h);if(!p)return USB_NO_DEVICE;
        if(!port||port>p->caps.ports||cmd<USB_PORT_RESET||cmd>USB_PORT_DISABLE)return USB_INVALID;
        return p->ops.portCommand(p->ctx,port,cmd);
    }
    uint32_t openDevice(uint32_t h,const UsbDeviceConfig& c,uint32_t& out){
        out=0;auto* p=host(h);if(!p)return USB_NO_DEVICE;
        if(!c.port||c.port>255||(!c.parent&&c.port>p->caps.ports)||!speed(c.speed)||!(p->caps.speeds&c.speed))return USB_INVALID;
        if(c.speed==USB_LOW?c.maxPacket0!=8:c.speed==USB_FULL?(c.maxPacket0!=8&&c.maxPacket0!=16&&c.maxPacket0!=32&&c.maxPacket0!=64):
            c.speed==USB_HIGH?c.maxPacket0!=64:c.maxPacket0!=512)return USB_INVALID;
        auto q=c;if(c.parent){auto* parent=dev(c.parent);if(!parent||parent->host!=p||!parent->addressed||(!parent->hubPorts||c.port>parent->hubPorts))return USB_INVALID;q.parent=parent->cookie;}
        for(auto* d=devices;d;d=d->next)if(d->host==p&&d->parent==c.parent&&d->port==c.port)return USB_BUSY;
        auto* d=make<Device>();if(!d)return USB_NO_MEMORY;const auto handle=token();if(!handle){release(d);return USB_NO_MEMORY;}
        uint32_t cookie=0;const auto rc=p->ops.openDevice(p->ctx,&q,&cookie);
        if(rc!=USB_OK||!cookie){release(d);return rc==USB_OK?USB_IO_ERROR:rc;}
        *d={devices,p,handle,cookie,c.parent,c.port,c.speed,false};devices=d;out=handle;return USB_OK;
    }
    uint32_t addressDevice(uint32_t h){
        auto* d=dev(h);if(!d)return USB_NO_DEVICE;if(d->addressed)return USB_OK;
        const auto rc=d->host->ops.addressDevice(d->host->ctx,d->cookie);if(rc==USB_OK)d->addressed=true;return rc;
    }
    uint32_t configureHub(uint32_t h,uint32_t ports,uint32_t think,uint32_t multi){
        auto* d=dev(h);if(!d||!d->addressed||!ports||ports>255||think>3||multi>1)return USB_INVALID;
        if(d->hubPorts)return USB_BUSY;
        const auto rc=d->host->ops.configureHub?d->host->ops.configureHub(d->host->ctx,d->cookie,ports,think,multi):USB_UNSUPPORTED;
        if(rc==USB_OK)d->hubPorts=ports;return rc;
    }
    uint32_t closeDevice(uint32_t h){
        auto* d=dev(h);if(!d)return USB_NO_DEVICE;
        for(auto* p=devices;p;p=p->next)if(p->parent==h)return USB_BUSY;
        for(auto* p=endpoints;p;p=p->next)if(p->dev==d)return USB_BUSY;
        const auto rc=d->host->ops.closeDevice(d->host->ctx,d->cookie);if(rc==USB_OK)erase(devices,d);return rc;
    }
    uint32_t openEndpoint(uint32_t h,const UsbEndpointConfig& c,uint32_t& out){
        out=0;auto* d=dev(h);if(!d)return USB_NO_DEVICE;
        if(c.type==USB_ISOCHRONOUS)return USB_UNSUPPORTED; // per-packet results reserved for a later ABI
        if(c.number>15||c.direction>USB_IN||c.type>USB_INTERRUPT||(!c.number&&c.type!=USB_CONTROL)||
            (c.number&&c.type==USB_CONTROL)||(!d->addressed&&c.number)||!c.maxPacket||c.maxPacket>1024||
            (c.type==USB_INTERRUPT&&!c.interval)||c.maxBurst>15||c.mult>2||
            (d->speed<USB_SUPER&&c.maxBurst)||(d->speed==USB_LOW&&(c.type==USB_BULK||c.maxPacket>8)))return USB_INVALID;
        if(c.type==USB_CONTROL){
            const auto size=c.maxPacket;
            if(d->speed==USB_LOW?size!=8:d->speed==USB_FULL?(size!=8&&size!=16&&size!=32&&size!=64):d->speed==USB_HIGH?size!=64:size!=512)return USB_INVALID;
            if(c.interval||c.maxBurst||c.mult)return USB_INVALID;
        }else if(c.type==USB_BULK){
            const auto size=c.maxPacket;
            if(d->speed==USB_FULL?(size!=8&&size!=16&&size!=32&&size!=64):d->speed==USB_HIGH?size!=512:size!=1024)return USB_INVALID;
            if(c.interval||c.mult)return USB_INVALID;
        }else {
            if(c.interval>255||(d->speed>=USB_HIGH&&c.interval>16)||
                (d->speed==USB_FULL&&c.maxPacket>64)||(d->speed!=USB_HIGH&&c.mult))return USB_INVALID;
        }
        for(auto* p=endpoints;p;p=p->next)if(p->dev==d&&p->config.number==c.number&&
            (c.type==USB_CONTROL||p->config.direction==c.direction))return USB_BUSY;
        auto* p=make<Endpoint>();if(!p)return USB_NO_MEMORY;const auto handle=token();if(!handle){release(p);return USB_NO_MEMORY;}
        uint32_t cookie=0;auto* host=d->host;const auto rc=host->ops.openEndpoint(host->ctx,d->cookie,&c,&cookie);
        if(rc!=USB_OK||!cookie){release(p);return rc==USB_OK?USB_IO_ERROR:rc;}
        *p={endpoints,d,handle,cookie,c};endpoints=p;out=handle;return USB_OK;
    }
    uint32_t closeEndpoint(uint32_t h){
        auto* p=ep(h);if(!p)return USB_NO_DEVICE;for(auto* j=jobs;j;j=j->next)if(j->endpoint==p)return USB_BUSY;
        auto* host=p->dev->host;const auto rc=host->ops.closeEndpoint(host->ctx,p->cookie);
        if(rc==USB_OK)erase(endpoints,p);return rc;
    }
    uint32_t resetEndpoint(uint32_t h){
        auto* p=ep(h);if(!p)return USB_NO_DEVICE;
        for(auto* j=jobs;j;j=j->next)if(j->endpoint==p)return USB_BUSY;
        auto* host=p->dev->host;return host->ops.resetEndpoint(host->ctx,p->cookie);
    }
    uint32_t submit(uint32_t h,const UsbTransfer& t,uint32_t& out){
        out=0;auto* p=ep(h);if(!p)return USB_NO_DEVICE;auto* host=p->dev->host;
        if(t.bytes>host->caps.maxTransfer||(t.bytes&&!t.buffer)||!t.timeoutMs||t.direction>USB_IN)return USB_INVALID;
        if(p->config.type==USB_CONTROL){const auto len=uint32_t(t.setup[6])|(uint32_t(t.setup[7])<<8);
            if(len!=t.bytes||(len&&t.direction!=((t.setup[0]&128)?USB_IN:USB_OUT)))return USB_INVALID;
        }else if(t.direction!=p->config.direction)return USB_INVALID;
        auto* j=make<Job>();if(!j)return USB_NO_MEMORY;const auto ticket=token();if(!ticket){release(j);return USB_NO_MEMORY;}
        const auto rc=host->ops.submit(host->ctx,p->cookie,ticket,&t);if(rc!=USB_OK){release(j);return rc;}
        *j={jobs,host,p,ticket,t.bytes,false};jobs=j;out=ticket;return USB_OK;
    }
    uint32_t cancel(uint32_t ticket){
        auto* j=job(ticket);if(!j)return USB_INVALID;if(j->disconnected)return USB_OK;
        if(j->host->stopped)return USB_BUSY;return j->host->ops.cancel(j->host->ctx,ticket);
    }
    uint32_t result(uint32_t ticket,UsbCompletion& out){
        auto* j=job(ticket);out={};if(!j)return USB_INVALID;
        if(j->disconnected)out={USB_DISCONNECTED,0};
        else {
            if(j->host->stopped)return USB_BUSY;
            const auto rc=j->host->ops.result(j->host->ctx,ticket,&out);if(rc!=USB_OK)return rc;
            if(out.status==USB_PENDING||out.status>USB_DISCONNECTED||out.actual>j->bytes)out={USB_IO_ERROR,0};
        }
        erase(jobs,j);return USB_OK;
    }
    bool clear(){
        bool ok=true;for(auto* p=hosts;p;){auto* next=p->next;if(stop(p,true)!=USB_OK)ok=false;p=next;}
        for(auto* j=jobs;j;){auto* next=j->next;if(j->disconnected)erase(jobs,j);j=next;}return ok;
    }
};
}
