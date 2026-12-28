#include "ipc_runtime.hpp"
#include "window_runtime.hpp"
#include "core/ipc.hpp"
#include "core/tasks.hpp"
#include "task_runtime.hpp"
#include "physical.hpp"
#include "interrupts.hpp"
#include "machine.h"

inline void* operator new(size_t,void* p) noexcept { return p; }

namespace os::x86 {
namespace {
ipc::Table* mailboxes;
using namespace user;
}
uint32_t ipcOpen(const char* name) {
    if (userStopping()) return Interrupted;
    if (name && !ipc::Table::validName(name)) return BadArgument;
    if (!mailboxes) {
        auto* p=allocate(sizeof(ipc::Table),memory::Owner::Kernel);
        if (!p) return Unavailable;
        mailboxes=new (p) ipc::Table{};
    }
    return mailboxes->open(currentTask(),name);
}
uint32_t ipcFind(const char* name) {
    if (!ipc::Table::validName(name)) return BadArgument;
    return mailboxes ? mailboxes->find(name) : NoPeer;
}
uint32_t ipcSend(const IpcSendRequest& request,const void* data) {
    if (userStopping()) return Interrupted;
    if (!mailboxes) return NoPeer;
    const auto result=mailboxes->send(currentTask(),request.destination,request.type,request.token,data,request.bytes);
    if (result==Ok) wakeIpc(request.destination);
    return result;
}
uint32_t ipcReceive(IpcMessage& message,uint32_t timeout) {
    const auto owner=currentTask();
    const bool forever=timeout==IpcForever;
    if (!forever && timeout>0x7fffffffu) return BadArgument;
    const auto deadline=timerTicks()+timeout;
    for (;;) {
        if (userStopping()) return Interrupted;
        if (!mailboxes) return NoPeer;
        const auto result=mailboxes->receive(owner,message);
        if (result!=Empty || !timeout) return result;
        if (!forever && task::due(timerTicks(),deadline)) return Timeout;
        if (!waitIpc(deadline,forever)) return Interrupted;
    }
}
bool ipcDetach(uint32_t owner) {
    if (!mailboxes || !mailboxes->exists(owner)) return true;
    if (mailboxes->close(owner)!=Ok) return false;
    if (mailboxes->size()) return true;
    auto* old=mailboxes;
    mailboxes=nullptr;
    return release(old,memory::Owner::Kernel);
}
uint32_t ipcClose() {
    if (!mailboxes || !mailboxes->exists(currentTask())) return NoPeer;
    return ipcDetach(currentTask()) ? Ok : Unavailable;
}
bool ipcPending(uint32_t owner) { return windowPending(owner) || (mailboxes && mailboxes->pending(owner)); }
bool ipcIdle() {
    logNumber("IPC EXIT endpoints=",mailboxes?mailboxes->size():0);
    logNumber(" queued=",mailboxes?mailboxes->queued():0);
    serial("\r\n");
    return !mailboxes;
}
}
