#include "apps/user_api.hpp"
#include "core/display_protocol.hpp"

namespace {
using namespace os::user;
DisplayResponse response;
}
extern "C" void app_main(unsigned) {
    using namespace os::user;
    if(invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=(Basic|DisplayService) ||
       invoke(Call::DisplayReceive,0)!=BadAddress || invoke(Call::DisplayReply,0)!=BadAddress ||
       invoke(Call::VideoFill,0)!=Denied || invoke(Call::PanelReceive,0)!=Denied ||
       invoke(Call::SharedCreate,0)!=Denied || invoke(Call::LibraryOpen,0)!=Denied ||
       invoke(Call::Allocate,4096)!=Denied || invoke(Call::IpcOpen,0)!=Denied)exit(1);
    log("DISPLAY SERVER USER READY\r\n");
    bool first=true;
    for(;;) {
        DisplayRequest q{};
        auto rc=invoke(Call::DisplayReceive,address(&q));
        if(rc==Interrupted)exit(0);
        if(rc!=Ok)exit(2);
        if(!os::display_server::plan(q,response))exit(3);
        if(first) {
            // Exercise checks against the real kernel, not only the host test.
            const auto token=response.token;response.token=token+1;
            if(invoke(Call::DisplayReply,address(&response))!=BadArgument)exit(4);
            response.token=token;
            const auto plane=response.commands[0].plane;
            response.commands[0].plane=SURFACE_SCREEN;
            if(invoke(Call::DisplayReply,address(&response))!=BadArgument)exit(5);
            response.commands[0].plane=plane;
            log("DISPLAY SERVER IPC VALIDATION PASS\r\n");
            first=false;
        }
        rc=invoke(Call::DisplayReply,address(&response));
        if(rc==Interrupted)exit(0);
        if(rc!=Ok)exit(6);
    }
}
