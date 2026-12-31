#pragma once
#include "core/task_api.hpp"

namespace os::task {
using app::TaskInfo;
using app::TaskState;
constexpr unsigned Capacity=app::MaxTasks;
constexpr unsigned None=Capacity;

// Stable slots keep contexts intact when another task exits. Round robin
// scans at most Capacity slots, beginning after the previous dispatch.
class Table {
    TaskInfo rows[Capacity]{};
    unsigned active=None, front=None, cursor=None, limit=0;
    uint32_t last=0;
public:
    unsigned current() const { return active; }
    unsigned foreground() const { return front; }
    const TaskInfo* at(unsigned i) const {
        return i<limit && rows[i].id ? &rows[i] : nullptr;
    }
    unsigned extent() const { return limit; }
    unsigned vacant() const { unsigned i=0; while(i<limit && rows[i].id)++i; return i; }
    unsigned size() const {
        unsigned count=0;
        for (unsigned i=0;i<limit;++i) if (rows[i].id) ++count;
        return count;
    }
    unsigned list(TaskInfo* out,unsigned capacity) const {
        unsigned n=0;
        for (const auto& r:rows) if (r.id) {
            if (out && n<capacity) out[n]=r;
            ++n;
        }
        return n;
    }
    unsigned create(module::Id program,uint32_t stackBytes,bool background=false,uint32_t addressSpace=0,uint8_t privilege=0,bool windowed=false) {
        if (module::panelProgram(program) || module::displayProgram(program) || module::wmProgram(program) || module::lazyService(program)) {
            if (!background || windowed || privilege!=3) return None;
            for (const auto& r:rows) if(r.id && r.program==program) return None;
        }
        if (module::windowProgram(program)) {
            if (!stackBytes || !background || !windowed || privilege!=3) return None;
        } else if (!stackBytes || (windowed ? (background || (privilege!=0 && privilege!=3) || (!module::documentProgram(program) && !module::settingsClient(program) && program!=module::Id::Syscall)) : background ? !module::backgroundProgram(program) :
            (!module::foregroundProgram(program) ||
            (front!=None && rows[front].state!=TaskState::WaitingChild)))) return None;
        unsigned slot=vacant();
        if (slot==Capacity) return None;
        // Exit records may outlive tasks; never alias a stale PID within a boot.
        if (last==0x7fffffffu) return None;
        ++last;
        if(slot==limit)++limit;
        const auto parent=!background && !windowed && front!=None ? rows[front].id : 0;
        rows[slot]={last,parent,program,stackBytes,0,0,addressSpace,TaskState::Ready,background,privilege,windowed};
        if (!background && !windowed) front=slot;
        return slot;
    }
    unsigned dispatchSlot(unsigned slot) {
        if(active!=None || !at(slot) || rows[slot].state!=TaskState::Ready)return None;
        active=slot;rows[slot].state=TaskState::Running;++rows[slot].dispatches;return slot;
    }
    unsigned dispatch() {
        if (active!=None) return None;
        if(!limit)return None;
        if(cursor>=limit)cursor=limit-1;
        for (unsigned n=0;n<limit;++n) {
            cursor=(cursor+1)%limit;
            auto& r=rows[cursor];
            if (r.id && r.state==TaskState::Ready) {
                return dispatchSlot(cursor);
            }
        }
        return None;
    }
    bool ready() const {
        for (unsigned i=0;i<limit;++i) if (rows[i].id && rows[i].state==TaskState::Ready) return true;
        return false;
    }
    bool preempt(bool serviceInput=false) {
        if (active==None || (!serviceInput && !ready())) return false;
        ++rows[active].preemptions;
        return suspend(TaskState::Ready);
    }
    bool noteRemotePreempt(unsigned slot){
        if(active!=slot||!at(slot)||rows[slot].privilege!=3)return false;
        ++rows[slot].preemptions;return true;
    }
    bool suspend(TaskState state) {
        if (active==None || state==TaskState::Running ||
            (rows[active].background && (state==TaskState::WaitingChild || state==TaskState::WaitingInput)) ||
            (!rows[active].background && rows[active].privilege!=3 && state==TaskState::Sleeping) ||
            ((state==TaskState::WaitingIpc || state==TaskState::WaitingSync || state==TaskState::WaitingApp || state==TaskState::WaitingPanel || state==TaskState::WaitingDisplay || state==TaskState::WaitingWm || state==TaskState::WaitingFiles || state==TaskState::RunningRemote) && rows[active].privilege!=3)) return false;
        rows[active].state=state;
        active=None;
        return true;
    }
    bool wake(unsigned slot) {
        const auto* r=at(slot);
        if (!r || (r->state!=TaskState::WaitingChild && r->state!=TaskState::WaitingInput &&
            r->state!=TaskState::Sleeping && r->state!=TaskState::WaitingIpc && r->state!=TaskState::WaitingSync &&
            r->state!=TaskState::WaitingApp && r->state!=TaskState::WaitingWindow && r->state!=TaskState::WaitingPanel && r->state!=TaskState::WaitingDisplay && r->state!=TaskState::WaitingWm && r->state!=TaskState::WaitingStorage && r->state!=TaskState::WaitingDisk && r->state!=TaskState::WaitingFiles && r->state!=TaskState::RunningRemote)) return false;
        rows[slot].state=TaskState::Ready;
        return true;
    }
    // Supervisor-only cancellation of an inactive independent task or root.
    bool terminate(unsigned slot) {
        const auto* r=at(slot);
        if(active!=None || !r || r->state==TaskState::Exited)return false;
        if(!r->background && !r->windowed && (slot!=front || r->parent || r->state==TaskState::WaitingChild))return false;
        rows[slot].state=TaskState::Exited;return true;
    }
    bool reap(unsigned slot) {
        const auto* r=at(slot);
        if (!r || r->state!=TaskState::Exited || (!r->background && !r->windowed && front!=slot)) return false;
        if (front==slot) {
            const auto parent=r->parent;
            front=None;
            if (parent) for (unsigned i=0;i<Capacity;++i)
                if (rows[i].id==parent) { front=i; break; }
        }
        rows[slot]={};
        while(limit && !rows[limit-1].id)--limit;
        return true;
    }
};
// Unsigned subtraction handles PIT counter wrap. Limit relative sleeps to
// half the counter range to keep the deadline comparison unambiguous.
inline bool due(uint32_t now,uint32_t deadline) { return now-deadline<0x80000000u; }
}
