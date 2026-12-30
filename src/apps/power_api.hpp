#pragma once
#include "core/power.hpp"
#include "apps/user_api.hpp"
namespace os::user {
inline uint32_t readPower(power::Status& status){return invoke(Call::PowerStatus,address(&status));}
// Only the system Power provider may request a transition. A successful
// request exits the provider through the ordinary clean shutdown route.
inline uint32_t requestPower(power::Mode mode){return invoke(Call::PowerRequest,mode);}
}
