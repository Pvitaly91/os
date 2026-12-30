#include "core/memory.hpp"
#include "page_pool_fixture.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"memory.cpp:%d: %s\n",__LINE__,#v); std::exit(1); } } while (0)

namespace {
using namespace os::memory;
constexpr uint32_t first=0x100000, P=PageSize;
constexpr auto app=Owner::Application, screen=Owner::Display;

void boundaries() {
    TestPagePool pool{};
    CHECK(!pool.init(nullptr,0,first));
    CHECK(pool.allocate(1,app)==0);
    // Entries can be out of order, duplicate, or adjacent within one page.
    const Range map[]={
        {first+3*P+1,1,2,1}, {first+11*P,2*P,4,1},
        {0,first+P/2,1,1}, {first+P/2,15*P,1,1},
        {first+2*P,4*P,1,1}, {first+5*P,P,2,0},
        {first+9*P,P,1,9}, {first+8*P,0,2,1},
        {0x100000000ULL,UINT64_MAX,1,1},
        {first+8*P,P,3,1}, {first+10*P,P,0xffff,1}
    };
    CHECK(!pool.init(map,MaxRanges+1,first));
    CHECK(pool.init(map,sizeof(map)/sizeof(*map),first));
    // Only 0..2, 4..7 and 13..14 survive.
    auto s=pool.stats();
    CHECK(s.totalKiB==36 && s.freeKiB==36 && s.blocks==0 && s.largestKiB==16);
    CHECK(!pool.allocate(0,app) && !pool.allocate(UINT32_MAX,app));
    CHECK(!pool.allocate(4*P+1,app));
    CHECK(pool.allocate(4*P,screen)==first+4*P);
    CHECK(pool.allocate(3*P-1,app)==first);
    CHECK(pool.allocate(2*P,app)==first+13*P);
    CHECK(pool.stats().peakKiB==36 && pool.stats().freeKiB==0 && !pool.allocate(1,app));
    CHECK(!pool.release(first,screen) && !pool.release(first+1,app));
    CHECK(!pool.release(first+P,app) && !pool.release(0,app));
    CHECK(pool.release(first,app) && !pool.release(first,app));
    CHECK(pool.releaseAll(app)==1 && pool.releaseAll(app)==0);
    CHECK(pool.stats().blocks==1 && pool.stats().freeKiB==20);
    CHECK(pool.releaseAll(screen)==1);
    CHECK(pool.stats().largestKiB==16 && pool.stats().peakKiB==36);
    const Range top[]={{0xffffd001ULL,UINT64_MAX,1,1}};
    CHECK(pool.init(top,1,first));
    CHECK(pool.stats().totalKiB==8);
    CHECK(pool.allocate(2*P,app)==0xffffe000);
    CHECK(pool.release(0xffffe000,app));
    const Range full[]={{0,UINT64_MAX,1,1}};
    CHECK(pool.init(full,1,first+1));
    CHECK(pool.stats().totalKiB==4194304-1028);
    CHECK(pool.allocate(1,app)==first+P);
    const Range capped={0,0x100000000ull,1,1};
    CHECK(pool.init(&capped,1,first,0xc0000000u));
    CHECK(pool.stats().totalKiB==(0xc0000000u-first)/1024);
    uint32_t base,pages;
    CHECK(pool.region(0,base,pages) && base==first && pages==(0xc0000000u-first)/P);
    CHECK(!pool.region(1,base,pages) && !pool.init(&capped,1,0,1));
    const Range unavailable[]={{0,first,1,1},{first,1024,1,1},{first+P,P,1,0}};
    CHECK(!pool.init(unavailable,3,first) && !pool.allocate(1,app));
}

void limits() {
    TestPagePool pool{};
    constexpr uint32_t Count=4096;
    const Range r={first,Count*P,1,1};
    CHECK(pool.init(&r,1,first));
    for (uint32_t i=0;i<Count;++i) CHECK(pool.allocate(1,app)==first+i*P);
    CHECK(!pool.allocate(1,app) && pool.stats().freeKiB==0 && pool.stats().blocks==Count);
    CHECK(pool.release(first+P,app));
    CHECK(pool.allocate(P,screen)==first+P);
    CHECK(pool.releaseAll(app)==Count-1);
    CHECK(pool.release(first+P,screen));
    CHECK(pool.stats().freeKiB==pool.stats().largestKiB);
    Range many[MaxRanges]{};
    for (uint32_t i=0;i<MaxRanges;++i) many[i]={first+i*2*P,P,1,1};
    CHECK(pool.init(many,MaxRanges,first) && pool.stats().totalKiB==4*MaxRanges);
    for (uint32_t i=0;i<MaxRanges;++i) CHECK(pool.allocate(P,app)==first+i*2*P);
    CHECK(pool.stats().freeKiB==0);
}

void stress() {
    // An independent per-page model checks the first fit and fragmentation.
    constexpr uint32_t count=128;
    const Range r={first,count*P,1,1};
    TestPagePool pool{};
    CHECK(pool.init(&r,1,first));
    struct Block { uint32_t pos,pages; Owner owner; };
    std::vector<Block> live;
    bool busy[count]{};
    uint32_t seed=123,peak=0;
    auto random=[&](){ seed=seed*1664525u+1013904223u; return seed>>8; };
    for (unsigned n=0;n<10000;++n) {
        if (!live.empty() && random()%10<4) {
            size_t i=random()%live.size();
            const auto b=live[i];
            CHECK(pool.release(first+b.pos*P,b.owner));
            for (uint32_t p=b.pos;p<b.pos+b.pages;++p) busy[p]=false;
            live.erase(live.begin()+i);
        } else {
            const uint32_t bytes=1+random()%(15*P), pages=(bytes+P-1)/P;
            const auto owner=random()%2 ? app : screen;
            uint32_t pos=0;
            for (;pos+pages<=count;++pos) {
                uint32_t j=0;
                while (j<pages && !busy[pos+j]) ++j;
                if (j==pages) break;
            }
            const auto address=pool.allocate(bytes,owner);
            if (pos+pages>count) CHECK(!address);
            else {
                CHECK(address==first+pos*P);
                live.push_back({pos,pages,owner});
                for (uint32_t j=0;j<pages;++j) busy[pos+j]=true;
            }
        }
        uint32_t used=0,run=0,largest=0;
        for (auto b:busy) {
            if (b) {++used; run=0;}
            else if (++run>largest) largest=run;
        }
        if (used>peak) peak=used;
        const auto s=pool.stats();
        CHECK(s.blocks==live.size() && s.freeKiB==4*(count-used));
        CHECK(s.peakKiB==4*peak && s.largestKiB==4*largest);
    }
    const auto apps=pool.releaseAll(app);
    CHECK(apps+pool.releaseAll(screen)==live.size());
    CHECK(pool.stats().largestKiB==4*count && !pool.stats().blocks);
}
void fragmented() {
    PagePool pool;
    const Range map={first,1024*P,1,1};
    CHECK(pool.prepare(&map,1,first));
    const auto metadata=pool.metadataBytes(),base=pool.metadataAddress();
    CHECK(metadata==8192 && base==first+1022*P);
    std::vector<uint64_t> storage(metadata/8);
    CHECK(pool.attach(storage.data(),metadata,base,2));
    CHECK(pool.stats().totalKiB==1022*4 && !pool.release(base,app));
    for(unsigned i=0;i<1022;++i)CHECK(pool.allocate(P,app)==first+i*P);
    for(unsigned i=0;i<1022;i+=2)CHECK(pool.release(first+i*P,app));
    auto d=pool.details();
    CHECK(d.reservedPages==2 && d.freeExtents==511 && d.largestPages==1 && d.freePages==511);
    CHECK(!pool.allocate(2*P,screen));
    for(unsigned i=0;i<400;++i){
        uint32_t n=0;const auto p=pool.allocateUpTo(400-i,screen,n);
        CHECK(p && n==1 && pool.ownedPages(p,screen)==1 && !pool.ownedPages(p,app));
    }
    d=pool.details();
    CHECK(d.ownerPages[1]==511 && d.ownerPages[2]==400 && d.freePages==111 && d.failedAllocations==1);
    CHECK(pool.releaseAll(screen)==400 && pool.releaseAll(app)==511);
    d=pool.details();
    CHECK(d.freePages==1022 && d.freeExtents==1 && d.largestPages==1022);
    CHECK(pool.stats().blocks==0 && !d.ownerPages[1] && !d.ownerPages[2]);
    std::printf("PASS fragmented pool: 400 scatter extents, metadata=%u bytes, searches=%u\n",metadata,d.searchSteps);
}
}
int main() {
    boundaries();
    limits();
    stress();
    fragmented();
    std::puts("PASS physical memory maps, page ownership and 10000 operations");
}
