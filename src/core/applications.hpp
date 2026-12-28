#pragma once
#include "core/identity.hpp"
#include "core/user_calls.hpp"

namespace os::application {
using namespace user;
struct Entry {
    AppRecord record{};
    void* arguments=nullptr; // kernel-owned copy; never on wire
};
inline bool valid(uint32_t program,uint32_t flags,uint32_t bytes) {
    return module::independentProgram(static_cast<module::Id>(program)) &&
        !(flags&~AppDetached) && bytes<=AppMaxArguments;
}
class Table {
    Entry rows[AppSlots]{};
public:
    Entry* at(unsigned i) { return i<AppSlots && rows[i].record.pid?&rows[i]:nullptr; }
    Entry* find(uint32_t pid) {
        for (auto& e:rows) if (pid && e.record.pid==pid) return &e;
        return nullptr;
    }
    Entry* vacant() {
        for (auto& e:rows) if (!e.record.pid) return &e;
        return nullptr;
    }
    bool insert(uint32_t pid,uint32_t launcher,uint32_t program,uint32_t flags,uint32_t bytes,void* data) {
        if (!pid || pid>=0x80000000u || !launcher || launcher==pid || find(pid) ||
            !valid(program,flags,bytes) || (!!bytes!=!!data)) return false;
        auto* e=vacant(); if (!e) return false;
        e->record={pid,launcher,program,flags,AppLive,bytes,0,AppNormal}; e->arguments=data;
        return true;
    }
    static bool visible(const Entry& e,uint32_t caller) {
        return caller && (e.record.pid==caller || e.record.launcher==caller);
    }
    static bool joinable(const Entry& e,uint32_t caller) {
        return caller && e.record.launcher==caller && !(e.record.flags&AppDetached);
    }
    // The runtime releases the argument allocation before calling finish.
    bool finish(uint32_t pid,uint32_t code,uint32_t kind) {
        auto* e=find(pid);
        if (!e || e->record.state!=AppLive || e->arguments) return false;
        if (!e->record.launcher || (e->record.flags&AppDetached)) *e={};
        else {
            e->record.state=AppExited;
            e->record.exitCode=code; e->record.exitKind=kind;
        }
        return true;
    }
    uint32_t detach(uint32_t pid,uint32_t caller) {
        auto* e=find(pid);
        if (!e) return NoPeer;
        if (!joinable(*e,caller)) return Denied;
        if (e->record.state==AppExited) *e={};
        else e->record.flags|=AppDetached;
        return Ok;
    }
    uint32_t consume(uint32_t pid,uint32_t caller,AppRecord& out) {
        auto* e=find(pid);
        if (!e) return NoPeer;
        if (!joinable(*e,caller)) return Denied;
        if (e->record.state!=AppExited) return Busy;
        out=e->record; *e={}; return Ok;
    }
    void launcherExit(uint32_t launcher) {
        for (auto& e:rows) if (e.record.pid && e.record.launcher==launcher) {
            if (e.record.state==AppExited) e={};
            else { e.record.launcher=0; e.record.flags|=AppDetached; }
        }
    }
    unsigned size() const { unsigned n=0; for (const auto& e:rows) if (e.record.pid) ++n; return n; }
    unsigned argumentBlocks() const { unsigned n=0; for (const auto& e:rows) if (e.arguments) ++n; return n; }
};
static_assert(sizeof(Table)<=4096,"application registry fits one RAM page");
}
