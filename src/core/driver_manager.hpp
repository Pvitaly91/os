#pragma once
#include "core/device_inventory.hpp"
#include "core/identity.hpp"
#include "core/user_calls.hpp"
#include <string.h>

namespace os::driver {
// Trusted resident OSM1 drivers: boot order and matching are registry data.
enum Flags : uint32_t { Required=1, PciMatch=2, Polling=4, Hotplug=8, PciClassMatch=16, BootBuiltin=32 };
enum State : uint32_t { Pending=0, Loaded, NoDevice, Disabled, MissingImage, InvalidImage, InitFailed, LoadFailed, PendingResources };
struct Spec { module::Id id; uint32_t kind,flags,target,secondary; uint32_t locationMask,locationValue; };
inline constexpr Spec specs[]={
    {module::Id::Video,device::Display,Required,device::Vga,0,0,0},
    {module::Id::Input,device::Keyboard,Required,device::Ps2Keyboard,device::Ps2Mouse,0,0},
    {module::Id::Audio,device::Audio,0,device::Speaker,0,0,0},
    {module::Id::Network,device::Network,PciMatch|Polling|Hotplug,0x813910ec,0,0,0},
    {module::Id::Uhci,device::Usb,PciMatch|PciClassMatch|Polling|Hotplug,0x0c0300,0,0,0},
    {module::Id::Ohci,device::Usb,PciMatch|PciClassMatch|Polling|Hotplug,0x0c0310,0,0,0},
    {module::Id::Ehci,device::Usb,PciMatch|PciClassMatch|Polling|Hotplug,0x0c0320,0,0,0},
    {module::Id::Xhci,device::Usb,PciMatch|PciClassMatch|Polling|Hotplug,0x0c0330,0,0,0},
    {module::Id::BootAhci,device::StorageController,PciMatch|PciClassMatch|Polling|BootBuiltin,0x010601,0,0,0},
    {module::Id::BootNvme,device::StorageController,PciMatch|PciClassMatch|Polling|BootBuiltin,0x010802,0,0,0}
};
constexpr unsigned Count=sizeof specs/sizeof specs[0];
constexpr unsigned index(module::Id id){for(unsigned i=0;i<Count;++i)if(specs[i].id==id)return i;return Count;}
constexpr bool registered(){
    if(Count>32)return false;
    for(unsigned i=0;i<Count;++i)if((!(specs[i].flags&BootBuiltin)&&module::location(specs[i].id)!=module::Folder::DRIVERS)||index(specs[i].id)!=i)return false;
#define OS_MODULE(value,symbol,name,role,address,folder) if(module::Role::role==module::Role::Driver&&index(module::Id::symbol)==Count)return false;
#include "core/modules.def"
#undef OS_MODULE
    return true;
}
static_assert(registered(),"each resident driver needs metadata");
constexpr uint32_t All=0xffffffffu>>(32-Count);
inline bool matches(const Spec& s,const device::Record& r){
    // Location masks describe the capabilities of the registered driver.
    return s.flags&PciMatch?r.bus==device::Pci&&((s.flags&PciClassMatch)?(r.pciClass>>8)==s.target:r.pciId==s.target)&&(r.bdf&s.locationMask)==s.locationValue:
        r.id==s.target&&r.bus==device::Legacy;
}
template<class Read> uint32_t select(const Spec& s,unsigned n,Read read){
    // Boot-critical legacy interfaces cannot depend on inventory allocation.
    if(!(s.flags&PciMatch))return s.target;
    uint32_t best=0;for(unsigned i=0;i<n;++i){device::Record r{};if(read(i,r)&&matches(s,r)&&(!best||r.id<best))best=r.id;}
    return best;
}
constexpr char PathName[]="C:\\OS\\Configs\\drivers.cfg";
constexpr unsigned ConfigCapacity=512;
struct Policy {
    uint32_t mask=All;
    bool enabled(unsigned i)const{return i<Count&&(mask&(1u<<i));}
    bool set(unsigned i,bool enabled){
        if(i>=Count||(!enabled&&(specs[i].flags&(Required|BootBuiltin))))return false;
        if(enabled)mask|=1u<<i;else mask&=~(1u<<i);return true;
    }
};
inline bool parse(const char* data,unsigned n,Policy& out){
    Policy next;uint32_t seen=0;unsigned pos=0;
    auto line=[&](const char*& p,unsigned& len){
        if(pos>=n)return false;
        const unsigned start=pos;while(pos<n&&data[pos]!='\n'){if(!data[pos])return false;++pos;}
        if(pos>=n)return false;
        len=pos-start;p=data+start;++pos;if(len&&p[len-1]=='\r')--len;return true;
    };
    if(!data||n>=ConfigCapacity)return false;
    const char* p=nullptr;unsigned len=0;
    if(!line(p,len)||len!=9||memcmp(p,"Version=1",9))return false;
    while(pos<n){
        if(!line(p,len)||len<3||p[len-2]!='='||(p[len-1]!='0'&&p[len-1]!='1'))return false;
        unsigned i=0;for(;i<Count;++i){const char* name=module::filename(specs[i].id);if(strlen(name)==len-2&&!memcmp(p,name,len-2))break;}
        if(i==Count||(seen&(1u<<i))||!next.set(i,p[len-1]=='1'))return false;
        seen|=1u<<i;
    }
    out=next;return true;
}
inline unsigned encode(const Policy& p,char (&out)[ConfigCapacity]){
    unsigned n=0;auto append=[&](const char* s){while(*s)out[n++]=*s++;};
    append("Version=1\n");
    for(unsigned i=0;i<Count;++i){append(module::filename(specs[i].id));out[n++]='=';out[n++]=p.enabled(i)?'1':'0';out[n++]='\n';}
    out[n]=0;return n;
}
enum CatalogFlags : uint32_t { ConfigFallback=1 };
struct Catalog {uint32_t count,revision,flags;};
struct Record {uint32_t id,kind,flags,state,deviceId,bootEnabled,nextEnabled,status,target,abi;};
struct ReadRequest {uint32_t index,out;};
struct SetRequest {uint32_t id,enabled,revision;};
static_assert(sizeof(Catalog)==12&&sizeof(Record)==40&&sizeof(ReadRequest)==8&&sizeof(SetRequest)==12,"driver ABI");
struct Attempt {uint32_t state,status;};
class Manager {
    Record rows[Count]{};
    Policy next{};
    uint32_t revision=0,flags=0;
public:
    void reset(Policy p,bool fallback){
        next=p;revision=1;flags=fallback?ConfigFallback:0;
        for(unsigned i=0;i<Count;++i){const auto& s=specs[i];rows[i]={uint32_t(s.id),s.kind,s.flags,Pending,0,p.enabled(i),p.enabled(i),user::Ok,s.target,module::Abi};}
    }
    template<class Match,class Start,class Report> bool boot(Match match,Start start,Report report,bool knownHardware=true,bool usbInputFallback=false){
        for(unsigned i=0;i<Count;++i){
            auto& r=rows[i];const auto& s=specs[i];if(r.state!=Pending){if((s.flags&Required)&&r.state!=Loaded&&!(usbInputFallback&&s.id==module::Id::Input))return false;continue;}
            r.deviceId=match(s);
            Attempt a{};
            if(!r.bootEnabled)a={Disabled,user::Ok};
            else if(!r.deviceId&&knownHardware)a={NoDevice,user::NoPeer};
            else a=start(s,r.deviceId);
            r.state=a.state;r.status=a.status;report(r);
            if((s.flags&Required)&&a.state!=Loaded&&!(usbInputFallback&&s.id==module::Id::Input))return false;
        }
        // Keep the required-input policy, but a successfully bound USB host
        // permits a USB-only machine to boot and enumerate its keyboard.
        if(usbInputFallback&&rows[index(module::Id::Input)].state!=Loaded){
            for(unsigned i=0;i<Count;++i)if(specs[i].kind==device::Usb&&rows[i].state==Loaded)return true;
            return false;
        }
        return true;
    }
    // Disconnect only drivers with an explicit runtime lifecycle. A disabled
    // boot policy stays disabled; a staged next-boot policy is never applied
    // early. Stop must revoke callbacks and quiesce hardware if still present.
    template<class Stop,class Report> void disconnect(uint32_t id,Stop stop,Report report){
        for(unsigned i=0;i<Count;++i){
            auto& r=rows[i];if(!(specs[i].flags&Hotplug)||r.deviceId!=id||!id)continue;
            if(r.state==Loaded)stop(specs[i]);
            r.deviceId=0;r.state=r.bootEnabled?NoDevice:Disabled;r.status=r.bootEnabled?user::NoPeer:user::Ok;
            report(r);
        }
    }
    template<class Match,class Ready,class Start,class Report>
    void reconcile(Match match,Ready ready,Start start,Report report,bool allowStart){
        if(!revision)return;
        for(unsigned i=0;i<Count;++i){
            const auto& s=specs[i];auto& r=rows[i];
            if(!(s.flags&Hotplug)||r.state==Loaded)continue;
            const auto id=match(s);
            if(!id)continue;
            // Failures are not retried continuously. A resource/identity
            // change calls disconnect(), resetting the attempt.
            if(id==r.deviceId&&r.state!=PendingResources&&r.state!=NoDevice)continue;
            const auto old=r;
            r.deviceId=id;
            Attempt a{};
            if(!r.bootEnabled)a={Disabled,user::Ok};
            else if(!ready(s,id)||!allowStart)a={PendingResources,user::Busy};
            else a=start(s,id);
            r.state=a.state;r.status=a.status;
            if(old.deviceId!=r.deviceId||old.state!=r.state||old.status!=r.status)report(r);
        }
    }
    Catalog catalog()const{return {revision?Count:0,revision,flags};}
    bool read(unsigned i,Record& r)const{if(!revision||i>=Count)return false;r=rows[i];return true;}
    template<class Save> uint32_t change(const SetRequest& q,Save save){
        if(!revision||q.enabled>1)return user::BadArgument;
        if(q.revision!=revision)return user::Busy;
        const unsigned i=index(module::Id(q.id));if(i==Count)return user::BadArgument;
        Policy proposal=next;if(!proposal.set(i,q.enabled!=0))return user::Denied;
        if(proposal.mask==next.mask&&!(flags&ConfigFallback))return user::Ok;
        const auto rc=save(proposal);if(rc!=user::Ok)return rc;
        next=proposal;rows[i].nextEnabled=q.enabled;flags=0;if(!++revision)++revision;return user::Ok;
    }
};
}
