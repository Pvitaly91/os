#pragma once
#include "apps/user_api.hpp"
#include "core/smp.hpp"

namespace os::vmm_demo {
using namespace user;
constexpr uint32_t Magic=0x564d4d34u,Normal=0,Stale=1,Retained=2;
constexpr uint32_t Page=4096,Prefix=0x3bf000,Heap=0xc0040000u;
constexpr unsigned Workers=8,Iterations=128;
struct Args {uint32_t magic,mode;};
inline bool fill(volatile uint32_t* p,uint32_t pages,uint32_t seed){
    if(!p)return false;
    for(uint32_t i=0;i<pages;++i){const auto off=i*(Page/4);
        if(p[off]||p[off+Page/4-1])return false;
        p[off]=seed^i;p[off+Page/4-1]=~(seed^i);
    }return true;
}
inline bool verify(const volatile uint32_t* p,uint32_t pages,uint32_t seed){
    for(uint32_t i=0;i<pages;++i){const auto off=i*(Page/4);
        if(p[off]!=(seed^i)||p[off+Page/4-1]!=~(seed^i))return false;
    }return true;
}
inline void awaitAp(){
    smp::Info topology{};
    if(invoke(Call::SmpInfo,address(&topology))!=Ok||topology.online<2)return;
    const auto start=ticks();
    while(uint32_t(ticks()-start)<100){
        if(invoke(Call::CurrentCpu)!=topology.bspId)return;
        if(!yield())return;
    }
}
inline void worker(uint32_t mode){
    bool ok=true;const auto pid=current();
    if(mode==Normal){
        // Leave exactly one page before a 4 MiB PDE boundary; each next
        // block crosses it. Removing both blocks must prune that page table.
        auto* prefix=static_cast<volatile uint32_t*>(allocate(Prefix));
        ok=address(const_cast<uint32_t*>(prefix))==Heap&&fill(prefix,Prefix/Page,pid);
        for(unsigned i=0;ok&&i<Iterations;++i){
            const uint32_t pages=2+(i%127),more=2+(i%17),seed=pid*65537u+i;
            auto* a=static_cast<volatile uint32_t*>(allocate(pages*Page));
            auto* b=static_cast<volatile uint32_t*>(allocate(more*Page));
            ok=address(const_cast<uint32_t*>(a))==Heap+Prefix&&fill(a,pages,seed)&&fill(b,more,~seed);
            if(ok&&i%8==0)ok=yield();
            ok=ok&&verify(a,pages,seed)&&verify(b,more,~seed)&&
                !release(const_cast<uint32_t*>(a)+Page/4);
            if(a){ok=(release(const_cast<uint32_t*>(a))!=0)&&ok;ok=!release(const_cast<uint32_t*>(a))&&ok;}
            if(b)ok=(release(const_cast<uint32_t*>(b))!=0)&&ok;
        }
        if(prefix){ok=ok&&verify(prefix,Prefix/Page,pid);ok=(release(const_cast<uint32_t*>(prefix))!=0)&&ok;}
        ok=ok&&!allocate(0)&&!allocate(0xffffffffu);
        if(ok){log("VMM WORKER PASS\r\n");exit();}
    }else if(mode==Stale){
        auto* p=static_cast<volatile uint32_t*>(allocate(Page));
        if(address(const_cast<uint32_t*>(p))==Heap&&fill(p,1,pid)){
            log("VMM STALE FAULT ARMED\r\n");awaitAp();
            if(release(const_cast<uint32_t*>(p))){
                // No syscall or voluntary handoff between free and access:
                // hardware must fault, including on the same AP.
                (void)*p;
            }
        }
    }else if(mode==Retained){
        awaitAp();auto* p=static_cast<volatile uint32_t*>(allocate(256*Page));
        if(fill(p,256,pid)){
            log("VMM RETAINED FAULT ARMED\r\n");awaitAp();
            (void)*reinterpret_cast<volatile uint32_t*>(0x10000);
        }
    }
    log("VMM WORKER ERROR\r\n");exit(1);
}
}
