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
void syncPoll(unsigned slot,uint32_t task,uint32_t now,bool stopping);
bool syncDetach(unsigned slot,uint32_t task);
bool syncIdle();
bool syncTryWait(uint32_t owner,const user::SyncWaitRequest&,uint32_t& result);
bool syncTrySignal(uint32_t owner,const user::SyncSignalRequest&,uint32_t& result,uint32_t& delivered);
bool syncTryReset(uint32_t owner,uint32_t handle,uint32_t& result);
bool syncTryInfo(uint32_t owner,uint32_t handle,user::SyncRecord&,uint32_t& result);
}
