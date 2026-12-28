#pragma once
#include "task_runtime.hpp"
#include "core/user_calls.hpp"
namespace os::x86 {
uint32_t documentCall(user::Call,uint32_t,const UserContext&);
uint32_t documentSurface(const UserContext&,user::Call,uint32_t,uint32_t,const user::SurfaceSubmitRequest*,user::SurfaceView*); void detachDocument(uint32_t,const app::Services&);
bool prepareSettingsEmbed(uint32_t);
void detachSettingsEmbed(uint32_t,uint32_t);
}
