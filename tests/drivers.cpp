#include "core/driver_manager.hpp"
#include <cstdio>
#include <cstdlib>
#define CHECK(v) do{if(!(v)){std::fprintf(stderr,"drivers.cpp:%d %s\n",__LINE__,#v);return 1;}}while(0)
using namespace os;
int main(){
    using namespace driver;
    Policy p;char out[ConfigCapacity];const auto size=encode(p,out);Policy decoded{};
    CHECK(parse(out,size,decoded)&&decoded.mask==All);
    auto parseText=[&](const char* text){return parse(text,unsigned(strlen(text)),decoded);};
    CHECK(parseText("Version=1\r\nRTL8139.DRV=0\r\n")&&!decoded.enabled(3));
    const auto before=decoded.mask;
    CHECK(!parseText("Version=1\nVGA.DRV=0\n")&&decoded.mask==before);
    CHECK(!parseText("Version=1\nSPEAKER.DRV=1\nSPEAKER.DRV=0\n"));
    CHECK(!parseText("Version=1\nROGUE.DRV=1\n")&&!parseText("Version=2\n")&&!parseText("Version=1\nRTL8139.DRV=2\n"));
    device::Record r[3]{};
    for(unsigned i=0;i<3;i++){r[i].bus=device::Pci;r[i].pciId=0x813910ec;}
    r[0].bdf=device::bdf(0,1,1);r[1].bdf=device::bdf(1,1,0);r[2].bdf=device::bdf(0,3,0);
    for(auto& d:r)d.id=device::PciIdBase|d.bdf;
    auto read=[&](unsigned i,device::Record& v){v=r[i];return true;};
    CHECK(select(specs[3],3,read)==r[0].id&&select(specs[3],2,read)==r[0].id);
    CHECK(select(specs[0],0,read)==device::Vga);
    auto limited=specs[3];limited.locationMask=0xff07;limited.locationValue=0;CHECK(select(limited,3,read)==r[2].id);
    Manager m;CHECK(m.catalog().count==0);m.reset(p,false);
    unsigned starts=0,reports=0;
    auto start=[&](const Spec&,uint32_t){++starts;return Attempt{Loaded,user::Ok};};
    auto match=[&](const Spec& spec){return select(spec,0,read);};
    auto report=[&](const Record&){++reports;};
    CHECK(m.boot(match,start,report)&&starts==3&&reports==Count);
    Record d{};CHECK(m.read(3,d)&&d.state==NoDevice&&d.deviceId==0&&d.bootEnabled);
    CHECK(m.boot(match,start,report)&&starts==3); // no duplicate activation
    unsigned saves=0;Policy saved;
    auto save=[&](const Policy& v){++saves;saved=v;return user::Ok;};
    CHECK(m.change({uint32_t(module::Id::Video),0,1},save)==user::Denied&&saves==0);
    CHECK(m.change({99,0,1},save)==user::BadArgument&&m.change({3,2,1},save)==user::BadArgument);
    CHECK(m.change({3,0,0},save)==user::Busy&&saves==0);
    CHECK(m.change({3,0,1},[](const Policy&){return user::Unavailable;})==user::Unavailable);
    CHECK(m.read(2,d)&&d.state==Loaded&&d.nextEnabled&&m.catalog().revision==1);
    CHECK(m.change({3,0,1},save)==user::Ok&&saves==1);
    CHECK(m.read(2,d)&&d.state==Loaded&&d.bootEnabled&&!d.nextEnabled&&m.catalog().revision==2);
    CHECK(m.change({3,0,1},save)==user::Busy);
    m.reset(saved,false);starts=reports=0;
    CHECK(m.boot(match,start,report)&&starts==2&&reports==Count&&m.read(2,d)&&d.state==Disabled);
    m.reset(p,false);starts=reports=0;
    CHECK(!m.boot(match,[&](const Spec&,uint32_t){++starts;return Attempt{MissingImage,user::NoPeer};},report)&&starts==1&&reports==1);
    CHECK(!m.boot(match,start,report)&&starts==1);
    m.reset(p,false);starts=reports=0;
    CHECK(m.boot([&](const Spec& spec){return select(spec,3,read);},[&](const Spec& spec,uint32_t){
        ++starts;return spec.id==module::Id::Network?Attempt{InvalidImage,user::InvalidImage}:Attempt{Loaded,user::Ok};
    },report)&&starts==4&&m.read(3,d)&&d.state==InvalidImage);
    // Runtime arrival requires actual assigned resources and a safe loader
    // boundary. Never activate twice, detach once, preserve staged policy.
    m.reset(p,false);starts=reports=0;
    CHECK(m.boot(match,start,report)&&starts==3);
    auto present=[&](const Spec& spec){return select(spec,3,read);};
    bool resources=false;auto ready=[&](const Spec&,uint32_t){return resources;};
    m.reconcile(present,ready,start,report,true);
    CHECK(m.read(3,d)&&d.state==PendingResources&&d.deviceId==r[0].id&&starts==3);
    resources=true;m.reconcile(present,ready,start,report,false);CHECK(starts==3);
    m.reconcile(present,ready,start,report,true);CHECK(m.read(3,d)&&d.state==Loaded&&starts==4);
    m.reconcile(present,ready,start,report,true);CHECK(starts==4);
    unsigned stops=0;auto stop=[&](const Spec&){++stops;};
    m.disconnect(r[1].id,stop,report);CHECK(stops==0);
    m.disconnect(r[0].id,stop,report);CHECK(stops==1&&m.read(3,d)&&d.state==NoDevice&&!d.deviceId);
    m.disconnect(r[0].id,stop,report);CHECK(stops==1);
    CHECK(m.change({uint32_t(module::Id::Network),0,1},save)==user::Ok);
    m.reconcile(present,ready,start,report,true);CHECK(starts==5&&m.read(3,d)&&d.bootEnabled&&!d.nextEnabled);
    m.reset(saved,false);starts=0;CHECK(m.boot(match,start,report)&&starts==3);
    m.reconcile(present,ready,start,report,true);CHECK(starts==3&&m.read(3,d)&&d.state==Disabled);
    // Boot storage is optional hardware but cannot be disabled via a policy
    // read from that same storage. Match AHCI programming interface only.
    constexpr auto ahci=index(module::Id::BootAhci);
    CHECK(ahci<Count&&(specs[ahci].flags&BootBuiltin)&&!(specs[ahci].flags&(Required|Hotplug)));
    device::Record sata{};sata.bus=device::Pci;sata.pciClass=0x01060101;
    CHECK(matches(specs[ahci],sata));sata.pciClass=0x01060000;
    CHECK(!matches(specs[ahci],sata));sata.pciClass=0x01018000;
    CHECK(!matches(specs[ahci],sata));
    CHECK(!p.set(ahci,false)&&!parseText("Version=1\nAHCI.BOOT=0\n"));
    CHECK(!strcmp(module::filename(module::Id::BootAhci),"AHCI.BOOT"));
    constexpr auto nvme=index(module::Id::BootNvme);
    CHECK(nvme<Count&&(specs[nvme].flags&BootBuiltin)&&!(specs[nvme].flags&(Required|Hotplug)));
    sata.pciClass=0x01080201;CHECK(matches(specs[nvme],sata)&&!matches(specs[ahci],sata));
    sata.pciClass=0x01080100;CHECK(!matches(specs[nvme],sata));
    CHECK(!p.set(nvme,false)&&!parseText("Version=1\nNVME.BOOT=0\n"));
    CHECK(!strcmp(module::filename(module::Id::BootNvme),"NVME.BOOT"));
    std::puts("PASS driver registry, boot matching, protected policy, failed write and restart");
}
