#include "core/sync.hpp"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"sync.cpp:%d %s\n",__LINE__,#v); std::exit(1); } } while (0)
using namespace os;
using namespace user;
struct Results {
    uint32_t task[32]{},status[32]{};
    unsigned n=0;
    void operator()(uint32_t id,uint32_t rc) { CHECK(n<32); task[n]=id; status[n++]=rc; }
    void expect(unsigned i,uint32_t id,uint32_t rc) const { CHECK(i<n && task[i]==id && status[i]==rc); }
};
int main() {
    sync::Table t{};
    Results r{};
    auto wake=[&](const sync::Waiter& w,uint32_t rc){r(w.task,rc);};
    CHECK(t.insert(0,1,{Mutex,0,1})==BadArgument);
    CHECK(t.insert(1,1,{Semaphore,2,1})==BadArgument);
    CHECK(t.insert(1,1,{Mutex,1,1})==Ok);
    auto* m=t.find(1);
    CHECK(m && m->holder==1 && !m->value);
    CHECK(m->acquire(1,0,0)==Busy && m->acquire(2,0,0)==Denied);
    CHECK(m->grant(2,3,SyncAll)==Denied && m->grant(1,2,SyncWaitRight)==Ok);
    CHECK(m->grant(1,3,SyncAll)==Ok && m->grant(1,4,SyncAll)==Ok);
    CHECK(m->acquire(2,0,0)==Timeout && m->signal(2,1,wake)==Denied);
    CHECK(m->acquire(2,SyncForever,0,17)==sync::Queued && m->queue[0].ticket==17);
    CHECK(m->acquire(3,4,0xfffffffeu)==sync::Queued);
    CHECK(m->acquire(4,SyncForever,0)==sync::Queued && t.waiting()==3);
    CHECK(m->grant(1,2,0)==Busy && m->grant(1,3,SyncWaitRight)==Busy);
    m->expire(1,wake); CHECK(!r.n);
    m->expire(2,wake); r.expect(0,3,Timeout);
    CHECK(m->signal(1,1,wake)==Ok && m->holder==2);
    r.expect(1,2,Ok);
    m->detach(2,wake); r.expect(2,4,Abandoned);
    CHECK(m->holder==4 && !m->rights(2) && !m->count);
    m->detach(4,wake); CHECK(m->value==1 && m->abandoned && !m->holder);
    CHECK(m->acquire(1,0,0)==Abandoned && !m->abandoned && m->holder==1);
    CHECK(m->signal(1,1,wake)==Ok && m->acquire(3,0,0)==Ok);
    m->detach(1,wake); CHECK(!t.find(1) && !t.held());
    CHECK(t.insert(2,1,{Semaphore,0,3})==Ok);
    auto* s=t.find(2);
    for (uint32_t i=2;i<=4;++i) {
        CHECK(s->grant(1,i,SyncWaitRight)==Ok);
        CHECK(s->acquire(i,SyncForever,0)==sync::Queued);
    }
    CHECK(s->signal(2,1,wake)==Denied && s->signal(1,4,wake)==BadArgument && !s->value && s->count==3);
    CHECK(s->signal(1,2,wake)==Ok && s->count==1 && !s->value);
    r.expect(3,2,Ok); r.expect(4,3,Ok);
    CHECK(s->signal(1,3,wake)==Ok && s->value==2 && !s->count);
    r.expect(5,4,Ok);
    CHECK(s->signal(1,2,wake)==BadArgument && s->value==2);
    CHECK(s->acquire(2,0,0)==Ok && s->acquire(3,0,0)==Ok && s->acquire(4,0,0)==Timeout);
    CHECK(s->reset(1)==BadArgument && s->acquire(4,0x80000000u,0)==BadArgument);
    s->close(wake);
    for (auto kind:{AutoEvent,ManualEvent}) {
        r.n=0;
        CHECK(t.insert(3,1,{kind,0,1})==Ok);
        auto* e=t.find(3);
        CHECK(e->grant(1,2,SyncWaitRight)==Ok && e->grant(1,3,SyncWaitRight)==Ok &&
              e->grant(1,4,SyncSignalRight)==Ok);
        CHECK(e->acquire(4,0,0)==Denied && e->reset(2)==Denied);
        CHECK(e->acquire(2,SyncForever,0)==sync::Queued && e->acquire(3,SyncForever,0)==sync::Queued);
        CHECK(e->signal(4,1,wake)==Ok); r.expect(0,2,Ok);
        if (kind==AutoEvent) { CHECK(r.n==1 && e->count==1); CHECK(e->signal(4,1,wake)==Ok); }
        r.expect(1,3,Ok);
        CHECK(e->signal(4,1,wake)==Ok && e->signal(4,1,wake)==Ok && e->value==1);
        CHECK(e->acquire(2,0,0)==Ok && e->acquire(3,0,0)==(kind==ManualEvent?Ok:Timeout));
        CHECK(e->reset(4)==Ok && e->acquire(2,0,0)==Timeout);
        CHECK(e->acquire(3,SyncForever,0)==sync::Queued);
        e->close(wake); r.expect(2,3,NoPeer);
    }
    for (unsigned i=1;i<=SyncSlots;++i) CHECK(t.insert(10+i,1,{AutoEvent,0,1})==Ok);
    CHECK(t.size()==SyncSlots && t.insert(100,1,{AutoEvent,0,1})==Busy);
    for (unsigned i=0;i<SyncSlots;++i) t.at(i)->detach(1,wake);
    CHECK(!t.size() && !t.waiting() && !t.held());
    std::printf("PASS synchronization FIFO, timeout wrap, handoff, ACL, abandonment, event modes, bounds; registry=%zu bytes\n",sizeof(t));
}
