#pragma once
#include "core/device_registry.hpp"

namespace os::pnp {
// Coalesced change notification: independent clients keep their own revision.
// Counters wrap naturally; no per-client queue or allocation is required.
enum Flags:uint32_t { Active=1, Partial=2 };
struct Status {uint32_t revision,added,removed,changed,flags,sweeps;};
static_assert(sizeof(Status)==24,"PnP ABI");
enum Event:uint32_t { Arrival=1,Removal,Change };
inline bool sameHardware(const device::Record& a,const device::Record& b){
    return a.pciId==b.pciId&&a.pciClass==b.pciClass;
}
inline bool sameResources(const device::Record& a,const device::Record& b){
    constexpr uint32_t mask=device::PciIrqHint|device::PciIoDecode|device::PciMemoryDecode;
    return a.irq==b.irq&&(a.flags&mask)==(b.flags&mask)&&a.barCount==b.barCount&&
        !memcmp(a.bars,b.bars,sizeof a.bars);
}
class Tracker {
    Status value{};
    uint32_t buses[8]{};
    unsigned bus=0,slot=0;
    uint32_t due=0;
    bool enabled=false;
    void event(Event e){
        if(e==Arrival)++value.added;else if(e==Removal)++value.removed;else ++value.changed;
        publish();
    }
public:
    void publish(){if(!++value.revision)++value.revision;}
    void noteBus(unsigned n){if(n<256)buses[n/32]|=1u<<(n%32);}
    template<class Read> void noteBridge(const device::Record& r,Read read){
        if((r.pciClass>>16)==0x0604){
            const auto v=read(r.bdf,24);const unsigned second=(v>>8)&255,last=(v>>16)&255;
            if(second>0&&second<=last)for(unsigned i=second;i<=last;++i)noteBus(i);
        }
    }
    void start(uint32_t now){value={1,0,0,0,Active,0};bus=slot=0;due=now;enabled=true;noteBus(0);}
    void stop(){enabled=false;value.flags&=~Active;}
    bool dueNow(uint32_t now)const{return enabled&&int32_t(now-due)>=0;}
    Status status(bool incomplete=false)const{auto s=value;if(incomplete)s.flags|=Partial;return s;}
    template<class Read,class Alloc,class Free,class Notify>
    void scanSlot(device::Registry& registry,unsigned b,unsigned s,Read read,Alloc alloc,Free release,Notify notify){
        using namespace device;
        uint32_t seen=0;
        scanPciSlot(b,s,read,[&](const Record& fresh){
            seen|=1u<<(fresh.bdf&7);noteBridge(fresh,read);
            auto* old=registry.find(fresh.id);
            if(old&&!sameHardware(*old,fresh)){
                const auto prior=*old;notify(Removal,prior);registry.erase(prior.id);event(Removal);old=nullptr;
            }
            if(!old){
                if(registry.add(fresh,alloc,release)){event(Arrival);notify(Arrival,fresh);}
            }else if(!sameResources(*old,fresh)){
                const auto prior=*old;
                // Publish raw resources but retain binding until the owner
                // decides whether it must stop/restart the driver.
                *old=fresh;old->driver=prior.driver;old->state=prior.state;
                old->flags|=prior.flags&Polled;
                event(Change);notify(Change,prior);
            }
            return true;
        });
        for(unsigned fn=0;fn<8;++fn)if(!(seen&(1u<<fn))){
            const auto* old=registry.find(PciIdBase|bdf(b,s,fn));
            if(old){const auto prior=*old;notify(Removal,prior);registry.erase(prior.id);event(Removal);}
        }
    }
    // At most eight slots every 20ms, and a full one-second idle between
    // sweeps. Track boot/bridge bus ranges; never continuously probe 256 buses
    // on a machine with only bus zero.
    template<class Read,class Alloc,class Free,class Notify>
    bool tick(uint32_t now,device::Registry& registry,Read read,Alloc alloc,Free release,Notify notify){
        if(!dueNow(now))return false;
        due=now+2;
        for(unsigned n=0;n<8;++n){
            scanSlot(registry,bus,slot,read,alloc,release,notify);
            if(++slot==32){
                slot=0;do{++bus;}while(bus<256&&!(buses[bus/32]&(1u<<(bus%32))));
                if(bus==256){bus=0;++value.sweeps;due=now+100;break;}
            }
        }
        return true;
    }
};
}
