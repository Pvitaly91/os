#include "apps/user_api.hpp"

namespace {
using os::app::BackgroundApi;
void number(const BackgroundApi& api,uint32_t n) {
    char buf[11];
    char* p=buf+10;
    *p=0;
    do { *--p=char('0'+n%10); n/=10; } while(n);
    api.log(p);
}
void event(const BackgroundApi& api,const char* name,uint32_t step) {
    api.log(name); number(api,api.current());
    api.log(" step="); number(api,step); api.log("\r\n");
}

// No service call or voluntary handoff while the register probe is live.
// DEC/JNZ leave CF set; the timer handler must preserve DF and CF as well
// as the distinct integer, x87 and XMM values of each instance.
bool probe(uint32_t id,unsigned fpMode) {
    uint32_t integerOk=0,x87Value=0,xmmValue=0;
    if (fpMode) { __asm fild id }
    if (fpMode==2) { __asm movss xmm0,dword ptr [id] }
    __asm {
        mov eax,id
        mov ebx,eax
        not ebx
        mov edx,eax
        xor edx,55aa55aah
        mov esi,eax
        add esi,17
        mov edi,eax
        sub edi,3
        mov ecx,1000000
        std
        stc
    spin:
        dec ecx
        jnz spin
        pushfd
        pop ecx
        cld
        and ecx,401h
        cmp ecx,401h
        jne bad
        cmp eax,id
        jne bad
        not ebx
        cmp ebx,eax
        jne bad
        xor edx,55aa55aah
        cmp edx,eax
        jne bad
        sub esi,17
        cmp esi,eax
        jne bad
        add edi,3
        cmp edi,eax
        jne bad
        mov integerOk,1
    bad:
    }
    if (fpMode) { __asm fistp x87Value }
    if (fpMode==2) { __asm movss dword ptr [xmmValue],xmm0 }
    return integerOk && (!fpMode || x87Value==id) && (fpMode!=2 || xmmValue==id);
}
}

// A finite, CPU-bound workload. It never calls yield(), sleep(), event()
// or any blocking API. Polling the clock and the shutdown flag is not a
// scheduling point. The only way to run another task during the loop is IRQ0.
static void cpu(const BackgroundApi* api) {
    const uint32_t id=api->current(),start=api->ticks();
    api->log("CPU START id="); number(*api,id); api->log(" fp="); number(*api,api->fpMode); api->log("\r\n");
    uint32_t steps=0;
    while (!api->stopRequested() && steps<8) {
        if (!probe(id,api->fpMode) || api->current()!=id) {
            event(*api,"CPU ERROR id=",steps);
            return;
        }
        const uint32_t elapsed=api->ticks()-start;
        if (elapsed/50>steps) {
            ++steps;
            event(*api,"CPU STEP id=",steps);
        }
    }
    event(*api,"CPU END id=",steps);
}
extern "C" void app_main(unsigned fpMode) { os::user::run(fpMode,cpu); }
