#include "apps/user_api.hpp"
#include "apps/application_demo.hpp"
#include <stddef.h>

namespace {
using os::app::BackgroundApi;
void number(const BackgroundApi& api,uint32_t n) {
    char buf[11];
    char* p=buf+10;
    *p=0;
    do { *--p=char('0'+n%10); n/=10; } while (n);
    api.log(p);
}
void report(const BackgroundApi& api,const char* event,uint32_t count) {
    api.log(event); number(api,api.current());
    api.log(" step="); number(api,count); api.log("\r\n");
}
}

// A finite demonstration workload. Each instance keeps independent code,
// stack and heap data. It deliberately never touches the desktop or disks.
static uint32_t worker(const BackgroundApi* api) {
    using namespace os::user;
    os::application_demo::WorkerArgs args{};
    const auto n=appArguments(&args,sizeof args);
    if (!n) args={12,50,0,0};
    else if (n!=sizeof args || !args.steps || args.steps>100 || !args.interval ||
             args.interval>500 || args.expectOrphan>1) return BadArgument;
    auto* data=static_cast<uint32_t*>(api->memory->allocate(4096));
    if (!data) { report(*api,"WORKER NO MEMORY id=",0); return Unavailable; }
    const uint32_t id=api->current();
    api->log("WORKER VA id="); number(*api,id);
    api->log(" addr="); number(*api,uint32_t(reinterpret_cast<size_t>(data))); api->log("\r\n");
    *data=id;
    uint32_t count=0;
    bool ok=true;
    while (count<args.steps && api->yield()) {
        if (*data!=id+count || api->current()!=id) {
            report(*api,"WORKER ERROR id=",count);
            ok=false;
            break;
        }
        ++count;
        ++*data;
        report(*api,"WORKER STEP id=",count);
        if (!api->sleep(args.interval)) break;
    }
    api->memory->release(data);
    report(*api,"WORKER END id=",count);
    if (args.expectOrphan) {
        AppRecord record{};
        if (appInfo(0,record)!=Ok || record.launcher || !(record.flags&AppDetached)) {
            log("APP ORPHAN ERROR\r\n"); return BadArgument;
        }
        log("APP ORPHAN PASS\r\n");
    }
    return ok?args.exitCode:BadArgument;
}
extern "C" void app_main(unsigned fpMode) {
    using namespace os::user;
    const OsMemory memory{allocate,release,stats};
    const BackgroundApi api{current,&memory,yield,sleep,log,ticks,stopRequested,fpMode};
    os::user::exit(worker(&api));
}
