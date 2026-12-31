#pragma once
#include "core/user_policy.hpp"

namespace os::smp {
// A restricted, value-only dispatch path. No process table, allocator,
// filesystem, IPC or userspace pointers may be accessed here.
struct LocalContext {uint32_t pid,caps,ticks,cpu;};
inline bool localScalar(user::Call call,const LocalContext& c,uint32_t& result){
    using namespace user;
    const auto cap=requiredCapability(call);
    if(!cap){result=Invalid;return true;}
    if(!(c.caps&cap)){result=Denied;return true;}
    if(c.caps&(PanelService|DisplayService|WmService))return false;
    switch(call){
    case Call::Current:result=c.pid;return true;
    case Call::Version:result=Abi;return true;
    case Call::Capabilities:result=c.caps;return true;
    case Call::Ticks:result=c.ticks;return true;
    case Call::CurrentCpu:result=c.cpu;return true;
    default:return false;
    }
}
}
