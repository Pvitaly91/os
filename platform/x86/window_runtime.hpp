#pragma once
#include "core/program.hpp"
#include "core/user_calls.hpp"
namespace os::x86 {
uint32_t createWindow(const app::Services&,const app::Session&,const char*,uint32_t,uint32_t,user::WindowInfo&);
uint32_t presentWindow(const app::Services&,const user::WindowPresentRequest&);
uint32_t windowSurface(const app::Services&,user::Call,uint32_t,uint32_t,const user::SurfaceSubmitRequest*,user::SurfaceView*); uint32_t readWindow(uint32_t,uint32_t,user::WindowEvent&);
uint32_t queryWindow(uint32_t,user::WindowInfo&);
uint32_t closeWindow(const app::Services&,uint32_t);
void detachWindow(uint32_t,const app::Services&);
void pumpWindows(const app::Services&);
bool userWindowFocused(const app::Services&);
bool windowPending(uint32_t);
bool windowsIdle();
bool requestWindowClose(uint32_t pid);
}
