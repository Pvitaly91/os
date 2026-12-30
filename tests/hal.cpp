#include "core/hal.hpp"
#include "core/hal_clock.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace os;
using namespace os::hal;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"HAL line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
namespace {
struct State {
    char order[128]{};
    unsigned size=0,fail=0,stage=0;
    bool vmOk=true,sessionOk=true,deviceOk=true;
    void event(char c){CHECK(size+1<sizeof order);order[size++]=c;order[size]=0;}
    bool begin(char c){event(c);return ++stage!=fail;}
};
State* state;
void log(const char*){}
Code loader(Files&,module::Id){return nullptr;}
OsMemory memoryApi{};
TaskRuntime tasks{};
OsInterrupts irq{};
const Platform platform{loader,log,nullptr,&memoryApi,&memoryApi,&tasks,&irq};
uint32_t mask;
uint32_t save(){const auto old=mask;mask=1;return old;}
void restore(uint32_t token){mask=token;}
void idleCpu(){}
uint32_t tick(){return 42;}
uint32_t clock(){return 77;}
void* alloc(uint32_t,memory::Owner){return nullptr;}
bool release(void*,memory::Owner){return false;}
bool range(uint64_t a,uint32_t n,bool){return a<64&&n<=64-a;}
int map(uint64_t,uint32_t){return 0;}
void powerProbe(){state->event('P');}
power::Status status(){return {};}
bool request(uint32_t){return true;}
void cancel(){}
void finalize(){state->event('F');}
const Machine mock{
    Abi,sizeof(Machine),{Architecture::X86,Firmware::Bios,32,4096,UserIsolation|VirtualMemory|Preemption,"mock x86"},&platform,
    {save,restore,idleCpu,tick},{alloc,release,range,map},
    {[]()->AddressSpace{return nullptr;},[](void*,uint32_t,uint32_t,void*,uint32_t,uint32_t)->AddressSpace{return nullptr;},
     [](AddressSpace){return true;},[](AddressSpace){return 0u;}},
    {[](void**,void*,void*,void*,AddressSpace){},[](void*){return 0u;},[](){},[](uint64_t){return true;},[](uint64_t,uint64_t){}},
    {powerProbe,status,request,cancel,finalize},clock,
    {
        [](void*){return state->begin('I');},[](void*){return state->begin('M');},
        [](void*){return state->begin('V');},[](void*){return state->begin('C');},
        [](void*){return state->begin('T');},[](void*){return state->begin('D');},
        [](void*){return state->begin('S');},[](void*){state->event('E');},
        [](void*,const DriveMount*& mounts,size_t& n){mounts=nullptr;n=0;state->event('B');},
        [](void*){state->event('s');},[](void*){state->event('e');return state->deviceOk;},
        [](void*){state->event('i');},[](void*){state->event('d');},
        [](void*){state->event('t');return true;},[](void*){state->event('l');return true;},
        [](void*){state->event('v');return state->vmOk;},[](void*){state->event('m');return true;}
    }
};
}
int os::runSession(const Platform& p,const DriveMount* mounts,size_t count){
    CHECK(&p==&platform&&!mounts&&!count);state->event('R');return state->sessionOk;
}
void os::stopDriverHardware(){state->event('x');}
int main(){
    CHECK(!active()&&hal_clock_now()==0&&valid(mock));
    auto m=mock;m.abi++;CHECK(!valid(m));m=mock;m.bytes--;CHECK(!valid(m));
    m=mock;m.boot.startTasks=nullptr;CHECK(!valid(m));m=mock;m.memory.userRange=nullptr;CHECK(!valid(m));m=mock;m.execution.switchContext=nullptr;CHECK(!valid(m));
    m=mock;m.description.addressBits=64;CHECK(!valid(m));
    m=mock;m.description.architecture=Architecture::Arm64;m.description.addressBits=64;
    m.description.firmware=Firmware::DeviceTree;m.description.pageBytes=16384;CHECK(valid(m));
    const char* expected[]={"","I","IMi","IMPVi","IMPVCiv","IMPVCTiv","IMPVCTDiv","IMPVCTDSdiv"};
    for(unsigned fail=1;fail<=7;++fail){
        State s{};s.fail=fail;state=&s;
        CHECK(!runKernel(mock,&s));CHECK(!std::strcmp(s.order,expected[fail]));
    }
    State s{};state=&s;CHECK(runKernel(mock,&s));CHECK(!std::strcmp(s.order,"IMPVCTDSEBRsxeidtlvm"));
    CHECK(active()==&mock&&bind(mock)&&!bind(m)&&hal_clock_now()==77&&ticks()==42);
    auto t=irqSave();auto nested=irqSave();CHECK(mask==1);irqRestore(nested);CHECK(mask==1);irqRestore(t);CHECK(!mask);
    CHECK(userRange(8,56,true)&&!userRange(8,57,true)&&!userRange(uint64_t(1)<<32,1,false));
    CHECK(requestPower(power::Restart));cancelPower();hal_finish_power();CHECK(s.order[s.size-1]=='F');
    State bad{};bad.vmOk=false;state=&bad;CHECK(!runKernel(mock,&bad)&&bad.order[bad.size-1]=='m');
    State devices{};devices.deviceOk=false;state=&devices;CHECK(!runKernel(mock,&devices)&&!std::strchr(devices.order,'l'));
    ClockScale scale;CHECK(scale.advance(1,3,2)==1&&scale.remainder==1);CHECK(scale.advance(1,3,2)==3&&scale.remainder==0);
    scale.now=0xffffffffu;CHECK(scale.advance(2,1,1)==1);
    ClockScale fs;CHECK(fs.advance(1000000,69841279,10000000)==6984127&&fs.remainder==9000000);
    DownCounter pit;pit.reset(90,0);CHECK(pit.sample(95,0,100)==5);
    CHECK(pit.sample(5,0,100)==10);CHECK(pit.sample(8,1,100)==3); // wrap already observed
    CHECK(pit.sample(10,3,100)==202); // two missed polling intervals
    pit.reset(90,0xffffffffu);CHECK(pit.sample(3,0,100)==13);
    std::puts("HAL ABI, boot lifecycle and rollback, IRQ token, time scale and wrap PASS");
}
