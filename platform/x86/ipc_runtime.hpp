#pragma once
#include "core/user_calls.hpp"

namespace os::x86 {
uint32_t ipcOpen(const char* name);
uint32_t ipcFind(const char* name);
uint32_t ipcSend(const user::IpcSendRequest& request,const void* data);
uint32_t ipcReceive(user::IpcMessage& message,uint32_t timeout);
uint32_t ipcCall(const user::IpcCallRequest&,const void* data,user::IpcMessage&);
uint32_t ipcReply(const user::IpcSendRequest&,const void* data);
uint32_t ipcClose();
bool ipcDetach(uint32_t owner);
bool ipcPending(uint32_t owner);
bool ipcIdle();
// AP operations: false means retry via the BSP broker, with no side effects.
bool ipcTryFind(const char* name,uint32_t& result);
bool ipcTrySend(uint32_t owner,const user::IpcSendRequest&,const void* data,bool reply,uint32_t& result);
bool ipcTryReceive(uint32_t owner,user::IpcMessage&,uint32_t timeout,uint32_t& result);
}
