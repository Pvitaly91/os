#pragma once
#include "core/user_calls.hpp"
#include "virtual.hpp"
namespace os::x86 {
uint32_t sharedCreate(uint32_t bytes,bool surface=false);
uint32_t sharedGrant(const user::SharedGrantRequest&);
uint32_t sharedMap(uint32_t handle,uint32_t rights,user::SharedView&,bool surface=false);
uint32_t sharedUnmap(uint32_t handle);
uint32_t sharedClose(uint32_t handle,bool surface=false);
uint32_t sharedInfo(uint32_t handle,user::SharedRecord&,bool surface=false);
const uint32_t* sharedSurfaceBacking(uint32_t handle,uint32_t owner,uint32_t bytes); bool sharedDetach(uint32_t task,vm::Directory dir);
bool sharedIdle();
uint32_t sharedOwnedKiB(uint32_t task);
bool sharedTryCreate(uint32_t owner,uint32_t bytes,uint32_t& result);
bool sharedTryMap(uint32_t owner,vm::Directory,uint32_t handle,uint32_t rights,user::SharedView&,uint32_t& result);
bool sharedTryUnmap(uint32_t owner,vm::Directory,uint32_t handle,uint32_t& result);
bool sharedTryClose(uint32_t owner,vm::Directory,uint32_t handle,uint32_t& result);
bool sharedTryRevoke(uint32_t owner,const user::SharedGrantRequest&,uint32_t& result);
bool sharedTryInfo(uint32_t owner,uint32_t handle,user::SharedRecord&,uint32_t& result);
}
