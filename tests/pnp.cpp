#include "core/pnp_manager.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"pnp.cpp:%d %s\n",__LINE__,#x);return 1;}}while(0)
using namespace os;
using namespace os::device;
static bool oom=false;
static unsigned allocations=0,frees=0;
static void* alloc(uint32_t n){if(oom)return nullptr;auto* p=std::malloc(n);if(p)++allocations;return p;}
static void freeMem(void* p){if(p){++frees;std::free(p);}}
int main(){
    Registry r;pnp::Tracker t;
    std::map<uint32_t,uint32_t> cfg;
    unsigned reads=0;std::vector<pnp::Event> events;
    auto read=[&](uint32_t f,unsigned off){++reads;auto i=cfg.find(f*256+off);return i==cfg.end()?~0u:i->second;};
    auto set=[&](uint32_t f,unsigned reg,uint32_t v){cfg[f*256+reg]=v;};
    auto add=[&](uint32_t f,uint32_t id,uint32_t cls){set(f,0,id);set(f,4,0);set(f,8,cls);set(f,12,0);set(f,60,0);for(unsigned i=0;i<6;++i)set(f,16+i*4,0);};
    auto notify=[&](pnp::Event e,const Record&){events.push_back(e);};
    const auto nic=bdf(0,5,0),unknown=bdf(0,6,0);
    t.start(10);CHECK(t.status().revision==1&&t.status().flags&pnp::Active);
    CHECK(!t.tick(9,r,read,alloc,freeMem,notify));
    add(nic,0x813910ec,0x02000000);add(unknown,0x12345678,0x0c030000);
    CHECK(t.tick(10,r,read,alloc,freeMem,notify)&&r.catalog().count==2);
    CHECK(t.status().added==2&&events.size()==2);
    const unsigned firstReads=reads;
    CHECK(!t.tick(11,r,read,alloc,freeMem,notify)&&reads==firstReads);
    t.scanSlot(r,0,5,read,alloc,freeMem,notify);
    CHECK(events.size()==2);
    auto* n=r.find(PciIdBase|nic);CHECK(n&&n->state==Detected);
    n->state=Ready;n->driver=37;n->flags|=Polled;
    set(nic,4,1);set(nic,16,0xd001);
    t.scanSlot(r,0,5,read,alloc,freeMem,notify);
    CHECK(t.status().changed==1&&r.find(PciIdBase|nic)->state==Ready&&(r.find(PciIdBase|nic)->flags&PciIoDecode));
    set(nic,0,~0u);t.scanSlot(r,0,5,read,alloc,freeMem,notify);
    CHECK(t.status().removed==1&&!r.find(PciIdBase|nic));
    add(nic,0x813910ec,0x02000000);t.scanSlot(r,0,5,read,alloc,freeMem,notify);
    CHECK(t.status().added==3&&r.find(PciIdBase|nic)->state==Detected);
    add(nic,0xabcd1234,0x03000000);t.scanSlot(r,0,5,read,alloc,freeMem,notify);
    CHECK(t.status().added==4&&t.status().removed==2&&r.find(PciIdBase|nic)->kind==Display);
    for(unsigned i=100;i<114;++i){Record row{};row.id=i;CHECK(r.add(row,alloc,freeMem));}
    oom=true;add(bdf(0,7,0),0x12345678,0x02000000);
    t.scanSlot(r,0,7,read,alloc,freeMem,notify);
    CHECK(r.catalog().count==16&&t.status(true).flags&pnp::Partial);
    oom=false;t.scanSlot(r,0,7,read,alloc,freeMem,notify);CHECK(r.catalog().count==17);
    // Bridge discovered at runtime expands the subsequent scan bus set.
    const auto bridge=bdf(0,10,0),child=bdf(2,0,0);
    add(bridge,0x12348086,0x06040000);set(bridge,12,0x10000);set(bridge,24,0x00020200);
    add(child,0x12345555,0x02000000);
    t.scanSlot(r,0,10,read,alloc,freeMem,notify);
    for(uint32_t now=12;now<200;now+=2)t.tick(now,r,read,alloc,freeMem,notify);
    CHECK(t.status().sweeps&&r.find(PciIdBase|child));
    t.stop();CHECK(!t.tick(300,r,read,alloc,freeMem,notify)&&!(t.status().flags&pnp::Active));
    r.clear(freeMem);CHECK(allocations==frees);
    std::puts("PASS bounded PCI scan, revisions, arrival, removal, replacement, resource changes, bridge discovery, OOM and cleanup");
}
