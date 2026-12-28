#pragma once
#include "core/user_calls.hpp"
namespace os::x86 {
uint32_t syncCreate(const user::SyncCreateRequest&);
uint32_t syncGrant(const user::SyncGrantRequest&);
uint32_t syncWait(const user::SyncWaitRequest&);
uint32_t syncSignal(const user::SyncSignalRequest&);
uint32_t syncReset(uint32_t handle);
uint32_t syncClose(uint32_t handle);
uint32_t syncInfo(uint32_t handle,user::SyncRecord&);
void syncPoll(uint32_t task,uint32_t now,bool stopping);
bool syncDetach(uint32_t task);
bool syncIdle();
}
