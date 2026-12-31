#include "core/smp.hpp"
#include "core/smp_syscall.hpp"
#include "core/tasks.hpp"
#include "core/user_calls.hpp"
#include "core/memory.hpp"
#include "page_pool_fixture.hpp"
#include <cstdio>
#include <cstdlib>

#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"tasks.cpp:%d %s\n",__LINE__,#v); std::exit(1); } } while (0)

namespace {
using namespace os;
using module::Id;
using app::TaskState;
using app::TaskInfo;
constexpr uint32_t stack=96*1024;

void finish(task::Table& table,unsigned slot) {
    CHECK(table.current()==slot);
    CHECK(table.suspend(TaskState::Exited));
    CHECK(table.reap(slot));
}
void lifecycle() {
    task::Table table{};
    CHECK(table.current()==task::None && table.foreground()==task::None);
    CHECK(!table.size() && table.dispatch()==task::None && !table.reap(0));
    CHECK(table.create(Id::Conio,stack)==task::None);
    CHECK(table.create(Id::Manager,0)==task::None);
    CHECK(table.create(Id::Worker,stack)==task::None);
    CHECK(table.create(Id::Editor,stack,true)==task::None);
    const unsigned fg=table.create(Id::Manager,stack);
    CHECK(fg!=task::None);
    const auto caller=table.at(fg)->id;
    CHECK(caller && !table.at(fg)->parent && table.at(fg)->state==TaskState::Ready);
    CHECK(table.dispatch()==fg && table.dispatch()==task::None);
    CHECK(table.create(Id::Editor,stack)==task::None);
    CHECK(table.suspend(TaskState::WaitingInput) && table.dispatch()==task::None);
    CHECK(table.wake(fg) && !table.wake(fg) && table.dispatch()==fg);
    CHECK(table.suspend(TaskState::WaitingChild));
    // Failed load leaves the waiting parent recoverable.
    CHECK(table.create(Id::Video,stack)==task::None && table.wake(fg) && table.dispatch()==fg);
    uint32_t previous=caller;
    for (int n=0;n<2000;++n) {
        CHECK(table.suspend(TaskState::WaitingChild));
        const auto child=table.create(Id::Editor,stack);
        CHECK(child!=task::None && child!=fg && table.dispatch()==child);
        TaskInfo rows[2]{};
        CHECK(table.list(nullptr,0)==2);
        CHECK(table.list(rows,1)==2 && rows[0].id==caller && !rows[1].id);
        CHECK(table.list(rows,2)==2 && rows[0].state==TaskState::WaitingChild);
        CHECK(rows[1].parent==caller && rows[1].id>previous && rows[1].stackBytes==stack);
        CHECK(rows[1].program==Id::Editor && rows[1].state==TaskState::Running);
        previous=rows[1].id;
        finish(table,child);
        CHECK(table.foreground()==fg && table.wake(fg) && table.dispatch()==fg);
    }
    finish(table,fg);
    CHECK(!table.size() && table.dispatch()==task::None);
}
void userForeground() {
    task::Table table{};
    auto slot=table.create(Id::Syscall,80*1024,false,0x100000,3);
    CHECK(slot!=task::None && table.dispatch()==slot && table.at(slot)->privilege==3);
    CHECK(table.suspend(TaskState::Sleeping) && table.dispatch()==task::None);
    CHECK(table.wake(slot) && table.dispatch()==slot);
    CHECK(table.suspend(TaskState::WaitingIpc) && table.dispatch()==task::None);
    CHECK(table.wake(slot) && table.dispatch()==slot);
    CHECK(table.suspend(TaskState::WaitingSync) && table.dispatch()==task::None);
    CHECK(table.wake(slot) && table.dispatch()==slot);
    CHECK(table.suspend(TaskState::WaitingStorage) && table.dispatch()==task::None);
    CHECK(table.wake(slot) && table.dispatch()==slot);
    CHECK(table.suspend(TaskState::WaitingDisk) && table.dispatch()==task::None);
    CHECK(table.wake(slot) && table.dispatch()==slot);
    finish(table,slot);
    CHECK(!table.size());
    CHECK(!smp::valid(0)&&smp::valid(smp::MaxRounds)&&!smp::valid(smp::MaxRounds+1)&&smp::work(0,1)==0x9e3779b9u);
    CHECK(user::requiredCapability(user::Call::SmpInfo)==user::Basic&&user::requiredCapability(user::Call::SmpCompute)==user::Basic);
    CHECK(user::Abi==36 && uint32_t(user::Call::StopRequested)==8 && uint32_t(user::Call::FileRead)==0x104 &&
          uint32_t(user::Call::IpcOpen)==0x500 && uint32_t(user::Call::SharedCreate)==0x600 &&
          uint32_t(user::Call::SyncCreate)==0x700 && uint32_t(user::Call::SyncInfo)==0x706 &&
          uint32_t(user::Call::AppLaunch)==0x800 && uint32_t(user::Call::AppDetach)==0x804 &&
          uint32_t(user::Call::WindowCreate)==0x900 && uint32_t(user::Call::WindowClose)==0x904 &&
          uint32_t(user::Call::DocState)==0xa00 && uint32_t(user::Call::DocStartSketch)==0xa0f &&
          uint32_t(user::Call::LibraryOpen)==0xb00 && uint32_t(user::Call::LibraryInfo)==0xb01 &&
          uint32_t(user::Call::SystemState)==0xc00 && uint32_t(user::Call::SystemPanel)==0xc03 &&
          uint32_t(user::Call::PanelReceive)==0xd00 && uint32_t(user::Call::PanelReply)==0xd01 &&
          uint32_t(user::Call::DisplayReceive)==0xe00 && uint32_t(user::Call::DisplayReply)==0xe01 &&
          uint32_t(user::Call::WmReceive)==0xf00 && uint32_t(user::Call::WmReply)==0xf01 &&
          module::userProgram(Id::Manager) && module::userProgram(Id::Editor) &&
          module::systemProgram(Id::Home) && module::systemProgram(Id::Desktop) && module::systemProgram(Id::Settings) &&
          module::userProgram(Id::Home) && module::userProgram(Id::Desktop) && module::userProgram(Id::Settings) && !module::systemProgram(Id::Manager));
    CHECK(module::userProgram(Id::DisplayServer) && module::backgroundProgram(Id::DisplayServer) &&
          !module::foregroundProgram(Id::DisplayServer) && !module::independentProgram(Id::DisplayServer));
    CHECK(table.create(Id::DisplayServer,8192)==task::None &&
          table.create(Id::DisplayServer,8192,true,0x100000,0)==task::None);
    auto display=table.create(Id::DisplayServer,8192,true,0x100000,3);
    CHECK(display!=task::None && table.create(Id::DisplayServer,8192,true,0x200000,3)==task::None);
    CHECK(table.dispatchSlot(display)==display && table.suspend(TaskState::WaitingDisplay));
    CHECK(!table.ready() && table.wake(display) && table.dispatchSlot(display)==display);
    CHECK(table.suspend(TaskState::Exited) && table.reap(display));
    CHECK(module::userProgram(Id::WindowManager) && module::backgroundProgram(Id::WindowManager) &&
          !module::foregroundProgram(Id::WindowManager) && !module::independentProgram(Id::WindowManager));
    CHECK(table.create(Id::WindowManager,8192)==task::None && table.create(Id::WindowManager,8192,true,0x100000,0)==task::None);
    auto manager=table.create(Id::WindowManager,8192,true,0x100000,3);
    CHECK(manager!=task::None && table.create(Id::WindowManager,8192,true,0x200000,3)==task::None);
    CHECK(table.dispatchSlot(manager)==manager && table.suspend(TaskState::WaitingWm));
    CHECK(!table.ready() && table.wake(manager) && table.dispatchSlot(manager)==manager);
    CHECK(table.suspend(TaskState::Exited) && table.reap(manager));
    CHECK(module::userProgram(Id::Taskbar) && module::backgroundProgram(Id::Taskbar) &&
          !module::foregroundProgram(Id::Taskbar) && !module::independentProgram(Id::Taskbar));
    CHECK(table.create(Id::Taskbar,8192)==task::None && table.create(Id::Taskbar,8192,true,0x100000,0)==task::None);
    auto service=table.create(Id::Taskbar,8192,true,0x100000,3);
    CHECK(service!=task::None && table.create(Id::Taskbar,8192,true,0x200000,3)==task::None);
    CHECK(table.dispatchSlot(service)==service && table.suspend(TaskState::WaitingPanel));
    CHECK(!table.ready() && table.dispatch()==task::None && table.wake(service) && table.dispatchSlot(service)==service);
    finish(table,service);
    auto legacy=table.create(Id::Manager,stack);
    CHECK(table.dispatch()==legacy && !table.suspend(TaskState::WaitingIpc) && !table.suspend(TaskState::WaitingSync) &&
          !table.suspend(TaskState::WaitingApp));
    finish(table,legacy);
    auto ipc=table.create(Id::Ipc,stack,true,0x100000,3);
    CHECK(table.dispatch()==ipc && table.suspend(TaskState::WaitingIpc));
    CHECK(table.dispatch()==task::None && table.wake(ipc) && table.dispatch()==ipc);
    finish(table,ipc);
}
void bounds() {
    task::Table table{};
    auto fg=table.create(Id::Settings,stack);
    CHECK(fg!=task::None && table.dispatch()==fg);
    for (unsigned i=1;i<task::Capacity;++i)
        CHECK(table.create(Id::Worker,stack,true)!=task::None);
    CHECK(table.create(Id::Worker,stack,true)==task::None);
    finish(table,fg);
    while (table.size()) finish(table,table.dispatch());
    CHECK(table.dispatch()==task::None);
}
void scheduler() {
    task::Table table{};
    const auto fg=table.create(Id::Manager,stack);
    const auto a=table.create(Id::Worker,stack,true,0x100000,3);
    const auto b=table.create(Id::Worker,stack,true,0x101000);
    CHECK(fg!=task::None && a!=task::None && b!=task::None);
    CHECK(table.at(a)->background && !table.at(a)->parent && table.at(a)->privilege==3);
    CHECK(table.at(fg)->privilege==0);
    CHECK(table.at(a)->addressSpace==0x100000 && table.at(b)->addressSpace==0x101000);
    CHECK(table.dispatch()==fg && table.suspend(TaskState::WaitingInput));
    for (unsigned i=0;i<10000;++i) {
        CHECK(table.dispatch()==a && table.preempt());
        CHECK(table.dispatch()==b && table.preempt());
    }
    CHECK(table.at(a)->dispatches==10000 && table.at(b)->dispatches==10000);
    CHECK(table.at(a)->preemptions==10000 && table.at(b)->preemptions==10000);
    CHECK(table.dispatch()==a && table.suspend(TaskState::Sleeping));
    CHECK(table.dispatch()==b && !table.preempt() && table.suspend(TaskState::Sleeping));
    CHECK(table.dispatch()==task::None);
    CHECK(table.wake(fg) && table.dispatch()==fg && table.suspend(TaskState::WaitingChild));
    const auto child=table.create(Id::Editor,stack);
    CHECK(child!=task::None && table.dispatch()==child);
    CHECK(table.wake(a) && table.suspend(TaskState::WaitingInput));
    CHECK(table.dispatch()==a);
    finish(table,a);
    const auto c=table.create(Id::Worker,stack,true);
    CHECK(c==a && table.at(c)->id!=table.at(b)->id);
    CHECK(table.wake(child) && table.dispatch()==child);
    finish(table,child);
    CHECK(table.foreground()==fg && table.wake(b) && table.wake(fg));
    // RR cursor wraps over empty slots; all ready tasks run once.
    for (int i=0;i<3;++i) finish(table,table.dispatch());
    CHECK(!table.size() && table.foreground()==task::None);
    CHECK(!task::due(0xfffffff0u,3) && !task::due(2,3) && task::due(3,3) && task::due(4,3));
    CHECK(task::due(0,0xffffffffu) && !task::due(0xffffffffu,0));
}
void ownership() {
    using namespace memory;
    TestPagePool pool{};
    const Range r{0x100000,2*stack+4*PageSize,1,1};
    CHECK(pool.init(&r,1,0x100000));
    const auto parent=taskOwner(1),child=taskOwner(2);
    auto a=pool.allocate(stack,Owner::Stack);
    auto buffer=pool.allocate(PageSize,parent);
    auto b=pool.allocate(stack,Owner::Stack);
    auto temporary=pool.allocate(2*PageSize,child);
    CHECK(a && b && b>=a+stack && buffer && temporary);
    CHECK(!pool.allocate(stack,Owner::Stack));
    CHECK(!pool.release(buffer,child) && !pool.release(temporary,parent) && !pool.release(a,parent));
    CHECK(pool.releaseAll(child)==1 && pool.releaseAll(child)==0);
    CHECK(pool.release(b,Owner::Stack) && pool.stats().blocks==2);
    CHECK(pool.release(buffer,parent) && pool.release(a,Owner::Stack));
    CHECK(pool.stats().freeKiB==pool.stats().totalKiB);
}
void remotePolicy(){
    using namespace user;
    const smp::LocalContext c{19,Basic,1234,7};
    uint32_t r=0;
    CHECK(smp::localScalar(Call::Current,c,r)&&r==19);
    CHECK(smp::localScalar(Call::CurrentCpu,c,r)&&r==7);
    CHECK(smp::localScalar(Call::Ticks,c,r)&&r==1234);
    CHECK(smp::localScalar(Call::Version,c,r)&&r==Abi);
    CHECK(smp::localScalar(Call::Capabilities,c,r)&&r==Basic);
    CHECK(smp::localScalar(Call::FileRead,c,r)&&r==Denied);
    CHECK(smp::localScalar(Call(0xffffffffu),c,r)&&r==Invalid);
    CHECK(!smp::localScalar(Call::Allocate,c,r));
    CHECK(!smp::localScalar(Call::SmpCompute,c,r));
    CHECK(!smp::localScalar(Call::Sleep,c,r));
    CHECK(!smp::localScalar(Call::Current,{1,Basic|PanelService,0,0},r));
    task::Table t{};auto a=t.create(Id::Worker,stack,true,0,3);
    CHECK(a!=task::None&&t.dispatch()==a&&t.suspend(TaskState::RunningRemote));
    CHECK(t.dispatch()==task::None&&t.wake(a)&&t.dispatch()==a);
    CHECK(t.noteRemotePreempt(a)&&t.at(a)->preemptions==1);
    finish(t,a);
}
}
int main() {
    lifecycle();
    bounds();
    userForeground();
    scheduler();
    ownership();
    remotePolicy();
    std::puts("PASS task transitions, parent resume, bounds and memory ownership");
}
