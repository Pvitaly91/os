#include "apps/user_api.hpp"
#include "core/wm_protocol.hpp"

extern "C" void app_main(unsigned) {
    using namespace os::user;
    if(invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=(Basic|WmService) ||
       invoke(Call::WmReceive,0)!=BadAddress || invoke(Call::WmReply,0)!=BadAddress ||
       invoke(Call::VideoFill,0)!=Denied || invoke(Call::DisplayReceive,0)!=Denied ||
       invoke(Call::SharedCreate,0)!=Denied || invoke(Call::LibraryOpen,0)!=Denied ||
       invoke(Call::Allocate,4096)!=Denied || invoke(Call::IpcOpen,0)!=Denied)exit(1);
    log("WINDOW MANAGER USER READY\r\n");
    bool first=true;
    for(;;){
        WmRequest q{};WmResponse r{};
        auto rc=invoke(Call::WmReceive,address(&q));
        if(rc==Interrupted)exit(0);if(rc!=Ok)exit(2);
        if(!os::wm::plan(q,r))exit(3);
        if(first){
            auto bad=r;++bad.token;
            if(invoke(Call::WmReply,address(&bad))!=BadArgument)exit(4);
            bad=r;bad.activate=WmNone+1;
            if(invoke(Call::WmReply,address(&bad))!=BadArgument)exit(5);
            log("WINDOW MANAGER IPC VALIDATION PASS\r\n");first=false;
        }
        rc=invoke(Call::WmReply,address(&r));
        if(rc==Interrupted)exit(0);if(rc!=Ok)exit(6);
    }
}
