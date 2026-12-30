#include "core/shared.hpp"
#include "core/memory.hpp"
#include "page_pool_fixture.hpp"
#include "core/surface.hpp"
#include <cstdio>
#include <cstdlib>

#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"shared.cpp:%d %s\n",__LINE__,#v); std::exit(1); } } while(0)
int main() {
    using namespace os;
    using namespace user;
    shared::Table t{};
    TestPagePool pool{};
    const memory::Range range{0x100000,64*4096,1,1};
    CHECK(pool.init(&range,1,0x100000));
    const auto backing=pool.allocate(4097,memory::Owner::Shared);
    CHECK(backing && t.insert(0,1,backing,4097)==BadArgument &&
          t.insert(1,1,backing+1,4097)==BadArgument &&
          t.insert(1,1,backing,0)==BadArgument && t.insert(1,1,backing,SharedMaxBytes+1)==BadArgument);
    CHECK(t.insert(1,1,backing,4097)==Ok && t.size()==1 && t.pages()==2);
    CHECK(t.insert(1,1,backing,4097)==BadArgument);
    auto* o=t.find(1);
    CHECK(o && t.slot(*o)==0 && o->owner==1 && o->canMap(1,SharedReadWrite)==Ok);
    CHECK(o->canMap(2,SharedRead)==Denied && o->grant(2,3,SharedRead)==Denied);
    CHECK(o->grant(1,1,SharedRead)==BadArgument && o->grant(1,2,SharedWrite)==BadArgument);
    CHECK(o->grant(1,2,SharedRead)==Ok && o->canMap(2,SharedReadWrite)==Denied);
    CHECK(o->canMap(2,SharedRead)==Ok);
    auto* reader=o->find(2);
    reader->mapped=SharedRead;
    CHECK(o->canMap(2,SharedRead)==Busy && o->grant(1,2,0)==Busy && o->grant(1,2,SharedReadWrite)==Busy);
    CHECK(o->grant(1,2,SharedRead)==Ok && t.mappings()==1 && !t.erase(*o));
    o->unmapped(*reader);
    CHECK(o->grant(1,2,0)==Ok && !o->find(2) && o->grant(1,2,0)==NoPeer);
    CHECK(o->grant(1,2,SharedReadWrite)==Ok && o->grant(1,3,SharedRead)==Ok);
    o->find(2)->mapped=SharedReadWrite;
    o->find(1)->mapped=SharedReadWrite;
    CHECK(t.mappings()==2);
    // A task's private reclaim must not free shared backing.
    CHECK(!pool.release(backing,memory::taskOwner(1)) && !pool.releaseAll(memory::taskOwner(1)));
    o->unmapped(*o->find(1)); o->retire();
    CHECK(!o->owner && !o->find(1) && !o->find(3) && o->find(2)->mapped==SharedReadWrite);
    CHECK(o->canMap(2,SharedReadWrite)==Denied && !o->disposable() && !t.erase(*o));
    o->unmapped(*o->find(2));
    CHECK(o->disposable() && !o->find(2) && pool.release(backing,memory::Owner::Shared) && t.erase(*o));
    CHECK(!t.size() && !t.find(1) && !t.mappings() && !t.pages());
    CHECK(pool.stats().blocks==0 && pool.stats().freeKiB==pool.stats().totalKiB);
    // Fill all slots, retire/reuse one with a different handle.
    for (unsigned i=0;i<SharedSlots;++i) CHECK(t.insert(10+i,1,0x100000+i*4096,1)==Ok);
    CHECK(t.insert(100,1,0x200000,1)==Busy);
    o=t.find(10); o->retire(); CHECK(t.erase(*o) && t.insert(100,1,0x200000,1)==Ok);
    CHECK(!t.find(10) && t.slot(*t.find(100))==0);
    for (unsigned i=0;i<SharedSlots;++i) { o=t.at(i); o->retire(); CHECK(t.erase(*o)); }
    CHECK(!t.size() && !t.pages());
    CHECK(t.insert(200,1,0x100000,4096,true)==Ok);
    o=t.find(200);CHECK(o->privateSurface && o->grant(1,2,SharedRead)==Denied && o->canMap(2,SharedRead)==Denied);
    o->retire();CHECK(t.erase(*o));
    CHECK(surface::bytes(480,300)==576000 && !surface::bytes(0,1) && !surface::bytes(0xffffffffu,0xffffffffu));
    SurfaceSubmitRequest q{1,200,480,300,10,20,40,50};
    CHECK(surface::damage(q,480,300) && !surface::full(q));
    q.w=0xffffffffu;CHECK(!surface::damage(q,480,300));q.w=40;q.x=480;CHECK(!surface::damage(q,480,300));
    q={1,200,480,300,0,0,480,300};CHECK(surface::damage(q,480,300) && surface::full(q));
    std::puts("PASS shared objects, grants, page ownership, deferred destruction and slot reuse");
}
