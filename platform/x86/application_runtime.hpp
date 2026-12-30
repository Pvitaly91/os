#pragma once
#include "core/session.hpp"
#include "core/user_calls.hpp"
namespace os::x86 {
bool releaseResidentModules();
bool residentContains(module::Id id,uint32_t base,uint32_t bytes);
Code loadModule(Files&,module::Id);
uint32_t moduleLoadStatus();
uint32_t readUserLibrary(module::Id,uint8_t*& image,uint32_t& bytes);
uint32_t launchApplication(module::Id,uint32_t flags,const void* arguments,uint32_t bytes);
uint32_t launchDialogProgram();
uint32_t launchSystemService(module::Id);
uint32_t launchExternal(const Path&,const Path&);
uint32_t launchWindow(const app::Session&,module::Id id=module::Id::Editor);
uint32_t applicationInfo(uint32_t pid,user::AppRecord&);
uint32_t applicationArguments(void* buffer,uint32_t capacity);
uint32_t applicationWait(const user::AppWaitRequest&,user::AppRecord&);
uint32_t applicationDetach(uint32_t pid);
bool applicationCompleted(uint32_t launcher,uint32_t pid);
bool applicationExit(uint32_t pid,uint32_t code,uint32_t kind);
bool applicationsIdle();
}
