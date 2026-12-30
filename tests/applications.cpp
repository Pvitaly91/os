#include "core/applications.hpp"
#include "core/tasks.hpp"
#include <cstdio>
#include <cstdlib>
#define CHECK(v) do { if (!(v)) { std::fprintf(stderr,"applications.cpp:%d %s\n",__LINE__,#v); std::exit(1); } } while (0)
int main() {
    using namespace os;
    using namespace user;
    using module::Id;
    application::Table t{};
    unsigned arg=123;
    CHECK(!application::valid(uint32_t(Id::Editor),0,0));
    CHECK(!application::valid(uint32_t(Id::Video),0,0));
    CHECK(application::valid(uint32_t(Id::FileInfo),0,AppMaxArguments));
    CHECK(!application::valid(uint32_t(Id::Worker),2,0));
    CHECK(!application::valid(uint32_t(Id::Worker),0,AppMaxArguments+1));
    CHECK(t.insert(2,1,uint32_t(Id::Worker),0,4,&arg));
    CHECK(t.insert(3,1,uint32_t(Id::Worker),0,0,nullptr));
    CHECK(!t.insert(2,1,uint32_t(Id::Worker),0,0,nullptr));
    CHECK(!t.insert(4,1,uint32_t(Id::Worker),0,4,nullptr));
    CHECK(t.argumentBlocks()==1 && t.size()==2);
    auto* e=t.find(2);
    CHECK(application::Table::visible(*e,1) && application::Table::visible(*e,2) &&
          !application::Table::visible(*e,3) && application::Table::joinable(*e,1));
    AppRecord r{};
    CHECK(t.consume(2,3,r)==Denied && t.consume(2,1,r)==Busy && t.detach(2,3)==Denied);
    CHECK(!t.finish(2,7,AppNormal)); // arg block must be released by backend
    e->arguments=nullptr;
    CHECK(t.finish(2,7,AppNormal) && t.consume(2,1,r)==Ok && r.exitCode==7 && r.state==AppExited);
    CHECK(!t.find(2) && t.consume(2,1,r)==NoPeer);
    CHECK(t.finish(3,14,AppFault) && t.find(3)->record.exitKind==AppFault);
    CHECK(t.detach(3,1)==Ok && !t.find(3));
    CHECK(t.insert(4,1,uint32_t(Id::FileInfo),0,0,nullptr) && t.detach(4,1)==Ok &&
          t.consume(4,1,r)==Denied && t.finish(4,0,AppNormal) && !t.find(4));
    CHECK(t.insert(5,1,uint32_t(Id::Worker),0,0,nullptr));
    CHECK(t.insert(6,1,uint32_t(Id::Worker),0,0,nullptr) && t.finish(6,0,AppNormal));
    t.launcherExit(1);
    CHECK(!t.find(6) && t.find(5)->record.launcher==0 && t.find(5)->record.flags==AppDetached);
    CHECK(t.finish(5,0,AppNormal) && !t.size());
    for (uint32_t i=0;i<AppSlots;++i) CHECK(t.insert(10+i,1,uint32_t(Id::Worker),0,0,nullptr));
    CHECK(t.size()==AppSlots && !t.vacant() && !t.insert(100,1,uint32_t(Id::Worker),0,0,nullptr));
    for (uint32_t i=0;i<AppSlots;++i) CHECK(t.finish(10+i,0,AppNormal));
    t.launcherExit(1); CHECK(!t.size() && !t.argumentBlocks());
    task::Table tasks{};
    const auto parent=tasks.create(Id::Syscall,96*1024,false,0x100000,3);
    CHECK(tasks.dispatch()==parent);
    const auto a=tasks.create(Id::FileInfo,96*1024,true,0x101000,3);
    const auto b=tasks.create(Id::FileInfo,96*1024,true,0x102000,3);
    CHECK(a!=task::None && b!=task::None && a!=b && tasks.at(a)->id!=tasks.at(b)->id);
    CHECK(tasks.suspend(app::TaskState::WaitingApp) && tasks.dispatch()==a);
    CHECK(tasks.suspend(app::TaskState::Exited) && tasks.reap(a));
    CHECK(tasks.dispatch()==b && tasks.suspend(app::TaskState::Sleeping));
    CHECK(tasks.wake(parent) && tasks.dispatch()==parent && tasks.suspend(app::TaskState::Exited) && tasks.reap(parent));
    CHECK(tasks.wake(b) && tasks.dispatch()==b && tasks.suspend(app::TaskState::Exited) && tasks.reap(b));
    CHECK(!tasks.size()); 
    std::printf("PASS independent registry, wait receipts, detach, launcher exit, bounds and scheduler; registry=%zu bytes\n",sizeof(t));
}
