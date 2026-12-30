#include "core/device_registry.hpp"
#include <cstdlib>
#include <cstdio>
#include <vector>
#include <map>
#define CHECK(v) do {if(!(v)){std::fprintf(stderr,"devices.cpp:%d %s\n",__LINE__,#v);return 1;}}while(0)
using namespace os::device;
static unsigned allocations=0, releases=0;
static bool fail=false;
void* alloc(uint32_t n){if(fail)return nullptr;auto p=std::malloc(n);if(p)++allocations;return p;}
void release(void* p){if(p){++releases;std::free(p);}}
int main(){
    std::map<uint32_t,uint32_t> cfg;
    auto set=[&](uint32_t f,unsigned reg,uint32_t v){cfg[f*256+reg]=v;};
    auto device=[&](uint32_t f,uint32_t id,uint32_t cls,uint32_t header){set(f,0,id);set(f,8,cls);set(f,12,header<<16);};
    device(bdf(0,1,0),0x56781234,0x06040000,0x81);
    set(bdf(0,1,0),16,0x1231);set(bdf(0,1,0),20,0x45600000);
    set(bdf(0,1,0),60,0x010b);
    device(bdf(0,1,4),0x813910ec,0x02000000,0);
    set(bdf(0,1,4),60,0x02ff);
    device(bdf(255,31,0),0x12348086,0x0c030000,0x7f);
    device(bdf(2,1,1),0x12348086,0x03000000,0); // function zero absent
    auto read=[&](uint32_t f,unsigned off){auto i=cfg.find(f*256+off);return i==cfg.end()?0xffffffffu:i->second;};
    std::vector<Record> found;
    CHECK(scanPci(read,[&](const Record& r){found.push_back(r);return true;}));
    CHECK(found.size()==3);
    CHECK(found[0].kind==Bridge && found[0].barCount==2 && found[0].bars[0]==0x1231 && found[0].irq==11 && (found[0].flags&PciIrqHint));
    CHECK(found[1].kind==Network && found[1].barCount==6 && found[1].irq==NoIrq);
    CHECK(found[2].bdf==bdf(255,31,0) && found[2].kind==Usb && found[2].barCount==0);
    CHECK(!scanPci(read,[](const Record&){return false;}));
    Registry r;
    for(unsigned i=1;i<=64;i++){Record v{};v.id=i;CHECK(r.add(v,alloc,release));}
    CHECK(r.catalog().count==64 && allocations==3 && releases==2);
    CHECK(!r.at(64) && r.find(8)==r.at(7));
    Record v{};v.id=64;CHECK(!r.add(v,alloc,release));
    v.id=65;fail=true;CHECK(!r.add(v,alloc,release));CHECK(r.catalog().flags&Incomplete);
    CHECK(r.catalog().count==64 && r.at(63)->id==64);
    fail=false;CHECK(r.add(v,alloc,release));CHECK(r.catalog().count==65);
    r.clear(release);CHECK(!r.catalog().count && !r.catalog().flags && allocations==releases);
    std::puts("PASS PCI discovery, BAR/IRQ metadata, dynamic registry and OOM cleanup");
}
