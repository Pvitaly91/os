#include "core/apic_topology.hpp"
#include "x86/pic.hpp"
#include "x86/ps2_queue.h"
#include "x86/ps2_keyboard.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"interrupts.cpp:%d %s\n",__LINE__,#v); std::exit(1); } } while (0)

namespace {
std::vector<unsigned> writes;
unsigned masterISR,slaveISR;
struct Ports {
    static uint8_t read(uint16_t port) {
        CHECK(port==0x20 || port==0xa0);
        return uint8_t(port==0x20 ? masterISR : slaveISR);
    }
    static void write(uint16_t port,uint8_t value) {
        writes.push_back((unsigned(port)<<8)|value);
    }
};
void expect(std::initializer_list<unsigned> values) {
    CHECK(writes==std::vector<unsigned>(values));
    writes.clear();
}
void first() { writes.push_back(1); }
void second() { writes.push_back(2); }

void routes() {
    os::x86::Pic8259<Ports> pic{};
    InterruptStats s{};
    pic.initialize();
    expect({0xa1ff,0x21ff,0x2011,0xa011,0x2120,0xa128,0x2104,0xa102,0x2101,0xa101,0xa1ff,0x21ff});
    CHECK(!pic.attach(0,first) && !pic.attach(2,first));
    CHECK(!pic.attach(16,first) && !pic.attach(1,nullptr));
    CHECK(!pic.detach(20,first) && !pic.detach(1,nullptr));
    pic.clock();
    expect({0xa1ff,0x21fe});
    s.ticks=UINT32_MAX;
    pic.dispatch(0,s);
    expect({0x2020});
    CHECK(s.ticks==0);
    CHECK(pic.attach(1,first));
    expect({0xa1ff,0x21fc});
    CHECK(!pic.attach(1,first) && !pic.attach(1,second));
    CHECK(!pic.detach(1,second));
    CHECK(pic.attach(12,second));
    expect({0xa1ef,0x21f8});
    pic.dispatch(1,s);
    expect({1,0x2020});
    pic.dispatch(12,s);
    expect({2,0xa020,0x2020});
    CHECK(s.keyboard==1 && s.mouse==1 && !s.unhandled);
    CHECK(pic.attach(15,first));
    expect({0xa16f,0x21f8});
    CHECK(pic.detach(12,second));
    expect({0xa17f,0x21f8}); // cascade still required
    CHECK(pic.attach(7,second));
    expect({0xa17f,0x2178});
    pic.dispatch(7,s);
    expect({0x200b});
    pic.dispatch(15,s);
    expect({0xa00b,0x2020});
    CHECK(s.spurious==2);
    masterISR=slaveISR=128;
    pic.dispatch(7,s);
    expect({0x200b,2,0x2020});
    pic.dispatch(15,s);
    expect({0xa00b,1,0xa020,0x2020});
    CHECK(s.spurious==2);
    CHECK(pic.detach(15,first));
    expect({0xa1ff,0x217c}); // last slave handler gone
    pic.dispatch(12,s);
    expect({0xa1ff,0x217c,0xa020,0x2020});
    CHECK(s.unhandled==1 && s.mouse==1);
    pic.dispatch(16,s);
    CHECK(s.unhandled==2);
    pic.stop();
    expect({0xa1ff,0x21ff});
}

// Synthetic firmware: two CPUs, two IOAPICs, PIT override and level-low SCI.
void apicRoutes(){
    using namespace os::apic;
    std::vector<uint8_t> m(44,0);m[0]='A';m[1]='P';m[2]='I';m[3]='C';m[39]=0xfe;m[38]=0xe0;m[40]=1;
    auto add=[&](std::initializer_list<uint8_t> e){m.insert(m.end(),e);};
    add({0,8,0,0,1,0,0,0});add({0,8,1,3,1,0,0,0});
    add({1,12,2,0,0,0,0xc0,0xfe,0,0,0,0});
    add({1,12,4,0,0,0x10,0xc0,0xfe,24,0,0,0});
    add({2,10,0,0,2,0,0,0,0,0});add({2,10,0,9,25,0,0,0,15,0});
    add({4,6,255,0,0,1});
    auto fix=[&](){unsigned n=unsigned(m.size());for(unsigned i=0;i<4;++i)m[4+i]=uint8_t(n>>(8*i));m[9]=0;uint8_t sum=0;for(auto b:m)sum+=b;m[9]=uint8_t(-sum);};
    fix();Topology t{};CHECK(parse(m.data(),unsigned(m.size()),t));
    CHECK(t.valid&&t.cpuCount==2&&t.cpuPresent[3]&&t.ioCount==2&&t.allNmi[1]);
    Range r[]={{0,24},{24,24}};Route out[IsaLines]{};
    CHECK(os::apic::routes(t,r,out));CHECK(out[0].gsi==2&&!out[2].valid&&out[9].io==1&&out[9].pin==1);
    CHECK(out[9].low==(Mask|0x29|(1u<<13)|(1u<<15)));CHECK(out[12].gsi==12);
    r[0].count=25;CHECK(!os::apic::routes(t,r,out));r[0].count=24;
    t.iso[9].gsi=1;CHECK(!os::apic::routes(t,r,out));t.iso[9].gsi=100;CHECK(!os::apic::routes(t,r,out));
    m[9]++;CHECK(!parse(m.data(),unsigned(m.size()),t)&&!t.valid);m[9]--;
    CHECK(!parse(m.data(),unsigned(m.size()-1),t));
    add({2,10,0,0,3,0,0,0,0,0});fix();CHECK(!parse(m.data(),unsigned(m.size()),t));m.resize(m.size()-10);
    add({9,16,0,0,1,0,0,0,1,0,0,0,0,0,0,0});fix();CHECK(!parse(m.data(),unsigned(m.size()),t));m.resize(m.size()-16);
    add({1,0});fix();CHECK(!parse(m.data(),unsigned(m.size()),t));
}
void keyboard() {
    Ps2Keyboard k{};
    CHECK(ps2_key(&k,0x2e)=='c' && !ps2_key(&k,0x1d));
    CHECK(ps2_key(&k,0x2e)==K_COPY && ps2_key(&k,0x2d)==K_CUT && ps2_key(&k,0x2f)==K_PASTE && ps2_key(&k,0x1e)==K_SELECT_ALL);
    CHECK(!ps2_key(&k,0x30)); // Ctrl+B is not a printable B.
    CHECK(!ps2_key(&k,0xe0) && !ps2_key(&k,0x1d) && !ps2_key(&k,0x9d));
    CHECK(ps2_key(&k,0x2e)==K_COPY); // right Ctrl remains held
    CHECK(!ps2_key(&k,0xe0) && !ps2_key(&k,0x9d) && ps2_key(&k,0x2e)=='c');
    CHECK(!ps2_key(&k,0x2a) && ps2_key(&k,0x2e)=='C');
    CHECK(!ps2_key(&k,0xe0) && ps2_key(&k,0x4b)==K_SELECT_LEFT);
    CHECK(!ps2_key(&k,0xe0) && !ps2_key(&k,0xaa) && ps2_key(&k,0x4d)==K_SELECT_RIGHT);
    CHECK(!ps2_key(&k,0xaa) && ps2_key(&k,0x4b)==K_LEFT);
    CHECK(!ps2_key(&k,0x1d));ps2_keyboard_reset(&k);CHECK(ps2_key(&k,0x2e)=='c');
}
void stream() {
    Ps2Queue q{};
    q.read=q.write=UINT32_MAX-1;
    CHECK(!ps2_pending(&q) && ps2_pop(&q,0)==-1);
    ps2_enqueue(&q,0x21,8);
    ps2_enqueue(&q,0x01,0x1e);
    ps2_enqueue(&q,0x21,0xff);
    CHECK(ps2_pending(&q) && ps2_pop(&q,1)==(Ps2Aux|8));
    CHECK(ps2_pop(&q,1)==-1 && ps2_pop(&q,0)==0x1e);
    CHECK(ps2_pop(&q,0)==(Ps2Aux|0xff) && !ps2_pending(&q));
    for (unsigned i=0;i<Ps2Capacity;++i) ps2_enqueue(&q,1,uint8_t(i));
    CHECK(!q.lost);
    for (unsigned i=0;i<Ps2Capacity;++i) CHECK(ps2_pop(&q,0)==uint8_t(i));
    for (unsigned i=0;i<Ps2Capacity+1;++i) ps2_enqueue(&q,1,0x2a);
    CHECK(q.lost==1 && q.pendingReset && ps2_pop(&q,0)==-1);
    ps2_discard(&q);
    CHECK(!ps2_pending(&q));
    ps2_enqueue(&q,0x81,0xaa);
    CHECK(ps2_pending(&q) && q.lost==2 && ps2_pop(&q,0)==-1);
    ps2_discard(&q);
    ps2_enqueue(&q,1,0x30);
    CHECK(ps2_pop(&q,0)==0x30 && !ps2_pending(&q));
}
}
int main() {
    routes();
    apicRoutes();
    stream();
    keyboard();
    std::puts("PASS MADT, IOAPIC routing, PIC remap, mask, cascade, spurious, EOI, timer and PS/2 stream");
}
