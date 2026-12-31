#pragma once
#include "sdk/system.hpp"
namespace os::user {
// Legacy adapter, no new mandatory RAM cost at process startup. A missing
// library (old OS or RAM pressure) uses the ABI-compatible kernel calls.
struct SystemMemoryAdapter {
    system::Api api{};
    bool attempted=false;
    bool ready=false;
    bool ensure(){
        if(!attempted){attempted=true;ready=openSystem(api)==Ok;}
        return ready;
    }
    void* allocate(uint32_t n){return ensure()?api.allocate(n).data:user::allocate(n);}
    int release(void* p){return ensure()?api.release(p)==Ok:user::release(p);}
    void stats(MemoryStats* out){if(ensure())(void)api.memoryStats(out);else user::stats(out);}
};
}
