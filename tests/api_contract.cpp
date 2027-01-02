#include "core/user_policy.hpp"
#include "core/conio_api.h"
#include "core/tui_api.h"
#include "core/user_gdi.h"
#include "core/user_gui.hpp"
#include "core/api_error.hpp"
#include "core/system_api.hpp"
#include "core/memory_api.h"
#include "core/device_inventory.hpp"
#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
#define CHECK(v) do { if(!(v)){std::fprintf(stderr,"api_contract.cpp:%d %s\n",__LINE__,#v);std::exit(1);} } while(0)
using namespace os::user;
using os::module::Id;
static_assert(offsetof(FileInfo,name)==12 && offsetof(FileInfo,reserved)==778 &&
    offsetof(PanelRequest,entries)==44 && offsetof(PanelResponse,surfaceToken)==1804 &&
    offsetof(SurfaceView,address)==4 && offsetof(SurfaceSubmitRequest,x)==16 &&
    offsetof(DocumentState,cursor)==4736,"fixed critical wire offsets");

namespace {
static_assert(sizeof(MemoryDetails)==72,"memory diagnostics wire layout");
struct Entry { const char* name; Call call; uint32_t capability; };
constexpr Entry entries[]={
#define OS_SYSCALL(name, number, capability) {#name,Call::name,os::user::capability},
#include "core/syscalls.def"
#undef OS_SYSCALL
};
uint32_t byte(uint32_t h,uint32_t b){return (h^(b&255))*16777619u;}
uint32_t word(uint32_t h,uint32_t v){for(unsigned i=0;i<4;++i)h=byte(h,v>>(8*i));return h;}
// Independent historical ABI 18 baseline. A changed identifier, number or
// access requirement must be reviewed explicitly rather than silently drifting.
void numbers(){
    CHECK(Abi==36 && os::module::Abi==38 && unsigned(Call::Capabilities)==10);
    uint32_t hash=2166136261u;
    for(auto e:entries){
        if(e.call==Call::UiProfile){CHECK(uint32_t(e.call)==0x0c15u && e.capability==Basic);continue;}
        if(e.call==Call::UiSelect){CHECK(uint32_t(e.call)==0x0c16u && e.capability==SystemUI);continue;}
        if(e.call==Call::UiIconRead){CHECK(uint32_t(e.call)==0x0c18u && e.capability==Basic);continue;}
        if(e.call==Call::UiReject){CHECK(uint32_t(e.call)==0x0c17u && e.capability==Basic);continue;}
        if(e.call==Call::ThemeState){CHECK(uint32_t(e.call)==0x0c13u && e.capability==Basic);continue;}
        if(e.call==Call::ThemeSelect){CHECK(uint32_t(e.call)==0x0c14u && e.capability==SystemUI);continue;}
        if(e.call==Call::DocRefreshTimer){CHECK(uint32_t(e.call)==0x0a15u && e.capability==Documents);continue;}
        if(e.call==Call::PreviewConnect){CHECK(uint32_t(e.call)==0x1202u && e.capability==Ipc);continue;}
        if(e.call==Call::FileRemovableMask){CHECK(uint32_t(e.call)==0x0119u&&e.capability==ReadFiles);continue;}
        if(e.call==Call::SmpInfo||e.call==Call::SmpCompute){CHECK(uint32_t(e.call)==(e.call==Call::SmpInfo?0x30du:0x30eu)&&e.capability==Basic);continue;}
        if(e.call==Call::SmpCpuStats){CHECK(uint32_t(e.call)==0x30fu&&e.capability==Basic);continue;}
        if(e.call==Call::CurrentCpu){CHECK(uint32_t(e.call)==0x310u&&e.capability==Basic);continue;}
        if(e.call==Call::PowerStatus||e.call==Call::PowerRequest){CHECK(uint32_t(e.call)==(e.call==Call::PowerStatus?0x30bu:0x30cu)&&e.capability==(e.call==Call::PowerStatus?Basic:SystemUI));continue;}
        if(e.call==Call::PnpStatus){CHECK(uint32_t(e.call)==0x308u&&e.capability==Basic);continue;}
        if(e.call==Call::ResourceCatalog||e.call==Call::ResourceRecord){
            CHECK(uint32_t(e.call)==(e.call==Call::ResourceCatalog?0x309u:0x30au)&&e.capability==Basic);continue;
        }
        // DocExecute is an additive extension; the 93 historical entries
        // must retain their original numbers, names and capabilities.
        if(e.call==Call::DriverCatalog || e.call==Call::DriverRecord || e.call==Call::DriverConfigure){CHECK(uint32_t(e.call)==(e.call==Call::DriverCatalog?0x305u:e.call==Call::DriverRecord?0x306u:0x307u) && e.capability==(e.call==Call::DriverConfigure?SystemUI:Basic));continue;} if(e.call==Call::DeviceCatalog || e.call==Call::DeviceRecord){CHECK(uint32_t(e.call)==(e.call==Call::DeviceCatalog?0x303u:0x304u) && e.capability==Basic);continue;} if(e.call==Call::FileDetails){CHECK(uint32_t(e.call)==0x0109u && e.capability==ReadFiles);continue;}
        if(e.call==Call::DocSearch){CHECK(uint32_t(e.call)==0x0a13u && e.capability==Documents);continue;}
        if(e.call==Call::SearchReveal){CHECK(uint32_t(e.call)==0x0905u && e.capability==Windows);continue;}
        if(e.call==Call::DocStartMenu){CHECK(uint32_t(e.call)==0x0a14u && e.capability==Documents);continue;}
        if(e.call==Call::AppRegistryRead){CHECK(uint32_t(e.call)==0x0c10u && e.capability==Basic);continue;}
        if(e.call==Call::AppRegistryDetails){CHECK(uint32_t(e.call)==0x0c11u && e.capability==Basic);continue;}
        if(e.call==Call::AppRegistryControl){CHECK(uint32_t(e.call)==0x0c12u && e.capability==Basic);continue;}
        if(e.call==Call::SystemProperties){CHECK(uint32_t(e.call)==0x0c0fu && e.capability==SystemUI);continue;}
        if(e.call==Call::DragControl){CHECK(uint32_t(e.call)==0x1300u && e.capability==Basic);continue;} if(e.call==Call::TaskMetadata){CHECK(uint32_t(e.call)==0x404u && e.capability==Tasks);continue;}
        if(e.call==Call::TaskTerminate || e.call==Call::TaskMonitor){CHECK(uint32_t(e.call)==(e.call==Call::TaskTerminate?0x402u:0x403u) && e.capability==Tasks);continue;}
        if(e.call==Call::SettingsCatalog || e.call==Call::SettingsLaunch){CHECK(uint32_t(e.call)==(e.call==Call::SettingsCatalog?0xc05u:0xc06u) && e.capability==Basic);continue;}
        if(e.call==Call::SettingsEmbed || e.call==Call::SettingsHosted || e.call==Call::SettingsSelect){CHECK(uint32_t(e.call)==(e.call==Call::SettingsEmbed?0xc07u:e.call==Call::SettingsHosted?0xc08u:0xc09u) && e.capability==SystemUI);continue;}
        if(e.call==Call::DocExecute){CHECK(uint32_t(e.call)==0xa10 && e.capability==Documents && requiredCapability(e.call)==Documents);continue;}
        if(e.call==Call::AssociationRead || e.call==Call::AssociationWrite || e.call==Call::AssociationResolve){CHECK(e.capability==Basic && uint32_t(e.call)==(e.call==Call::AssociationRead?0xc0au:e.call==Call::AssociationWrite?0xc0bu:0xc0cu));continue;}
        if(e.call==Call::ModalRun || e.call==Call::ModalRead || e.call==Call::ModalReply || e.call==Call::AssociationSet){CHECK(e.capability==Basic && uint32_t(e.call)==(e.call==Call::ModalRun?0x1100u:e.call==Call::ModalRead?0x1101u:e.call==Call::ModalReply?0x1102u:0xc0du));continue;}
        if(e.call==Call::DocExecutePath){CHECK(uint32_t(e.call)==0xa11 && e.capability==Documents);continue;}
        if(e.call==Call::FileVersion || e.call==Call::FileReadVersion || e.call==Call::FileSame){
            CHECK(e.capability==ReadFiles && uint32_t(e.call)==(e.call==Call::FileVersion?0x105u:e.call==Call::FileReadVersion?0x106u:0x107u));continue;
        }
        if(e.call==Call::FileWatch){CHECK(uint32_t(e.call)==0x108u && e.capability==ReadFiles);continue;} if(e.call==Call::ApplicationMetadata){CHECK(uint32_t(e.call)==0xc0eu && e.capability==Basic);continue;} if(e.call==Call::FileSaveVersion){CHECK(uint32_t(e.call)==0x115u && e.capability==WriteFiles);continue;}
        if(e.call==Call::DocBind){CHECK(uint32_t(e.call)==0xa12u && e.capability==Documents);continue;}
        if(e.call==Call::MemoryDetails){CHECK(uint32_t(e.call)==0xbu && e.capability==Basic);continue;}
        if(e.call==Call::ClipboardConnect){CHECK(uint32_t(e.call)==0x1200u && e.capability==Ipc);continue;}
        if(e.call==Call::IpcCall || e.call==Call::IpcReply){CHECK(uint32_t(e.call)==(e.call==Call::IpcCall?0x505u:0x506u) && e.capability==Ipc);continue;}
        if(e.call==Call::FileGuarded){CHECK(uint32_t(e.call)==0x118u && e.capability==WriteFiles);continue;}
        if(e.call==Call::FileMutation){CHECK(uint32_t(e.call)==0x117u && e.capability==WriteFiles);continue;} if(e.call==Call::FileOpsConnect || e.call==Call::FileTransfer){CHECK(uint32_t(e.call)==(e.call==Call::FileOpsConnect?0x1201u:0x116u) && e.capability==(e.call==Call::FileOpsConnect?Ipc:WriteFiles));continue;} for(auto p=e.name;*p;++p)hash=byte(hash,*p);hash=byte(hash,0);
        hash=word(word(hash,uint32_t(e.call)),e.capability);
        CHECK(requiredCapability(e.call)==e.capability);
        CHECK(e.capability && !(e.capability&(e.capability-1)));
    }
    CHECK(sizeof(entries)/sizeof(entries[0])==157 && hash==0x467275cfu);
    for(uint32_t n=0;n<=0x1300;++n){
        uint32_t mask=0;unsigned matches=0;
        for(auto e:entries)if(uint32_t(e.call)==n){++matches;mask=e.capability;}
        CHECK(matches<=1 && requiredCapability(Call(n))==mask);
    }
    CHECK(!requiredCapability(Call(0xffffffffu)) && !requiredCapability(Call(0x80000000u)));
}
void policy(){
    CHECK(programCapabilities(Id::External,false)==(Basic|ReadFiles|Shared|Windows|Surfaces|Ipc));
    CHECK(programCapabilities(Id::Video,true)==0 && programCapabilities(Id::Gdi,false)==0);
    CHECK(programCapabilities(Id::Home,true)==(Basic|UI|SystemUI|ReadFiles|Tasks|Ipc|Shared));
    CHECK(programCapabilities(Id::Desktop,true)==(Basic|UI|SystemUI|Surfaces|ReadFiles|WriteFiles|Ipc|Shared));
    CHECK(programCapabilities(Id::Settings,true)==(Basic|UI|SystemUI|Documents|Surfaces|Ipc|Shared));
    CHECK(programCapabilities(Id::TaskManager,true)==(Basic|UI|SystemUI|Documents|Surfaces|Tasks|Ipc|Shared));
    CHECK(programCapabilities(Id::MouseConfig,true)==programCapabilities(Id::Settings,true));
    CHECK(programCapabilities(Id::Home,false)==Basic && programCapabilities(Id::Desktop,false)==Basic);
    CHECK(programCapabilities(Id::Syscall,true)==ForegroundCaps && programCapabilities(Id::Syscall,false)==Basic);
    CHECK(programCapabilities(Id::Manager,true)==(Basic|ReadFiles|WriteFiles|Documents|Surfaces|Ipc|Shared));
    CHECK(programCapabilities(Id::Preview,false)==(Basic|ReadFiles|Ipc|Shared));
    CHECK(os::module::lazyService(Id::Preview) && !os::module::foregroundProgram(Id::Preview) && !os::module::independentProgram(Id::Preview));
    CHECK(os::module::userLibrarySlot(Id::UiFx)==11 && !os::module::formatLibrary(Id::UiFx));
    CHECK(os::module::location(Id::UiFx)==os::module::Folder::LIBS && !os::module::residentLibrary(Id::UiFx));
    CHECK(uiClient(Id::Manager,programCapabilities(Id::Manager,true)) && uiClient(Id::Taskbar,programCapabilities(Id::Taskbar,false)));
    CHECK(!uiClient(Id::Preview,programCapabilities(Id::Preview,false)) && !uiClient(Id::Manager,Basic));
    CHECK(!uiEnabled(Invalid) && !uiEnabled(UiBootEnhanced|UiFailed) && uiEnabled(UiBootEnhanced|UiRendering));
    unsigned slot=6;
    for(auto id:{Id::Format,Id::FmtTxt,Id::FmtBmp,Id::FmtPng,Id::FmtJpeg}){
        CHECK(os::module::userLibrary(id) && !os::module::residentLibrary(id));
        CHECK(os::module::userLibrarySlot(id)==slot++ && os::module::location(id)==os::module::Folder::FILETYPES);
    }
    CHECK(os::module::userLibrarySlot(Id::FmtSvg)==12 && os::module::formatLibrary(Id::FmtSvg) && !os::module::residentLibrary(Id::FmtSvg));
    CHECK(programCapabilities(Id::Editor,false)==programCapabilities(Id::Manager,true));
    CHECK(programCapabilities(Id::Window,false)==(Basic|Windows|Shared|Surfaces));
    CHECK(programCapabilities(Id::TransferManager,false)==(Basic|Ipc|Shared|Windows|Surfaces));
    CHECK(programCapabilities(Id::Search,false)==(Basic|ReadFiles|Shared|Windows|Surfaces));
    CHECK(programCapabilities(Id::AppManager,false)==(Basic|ReadFiles|Shared|Windows|Surfaces));
    CHECK(programCapabilities(Id::RecycleBin,false)==(Basic|ReadFiles|Ipc|Shared|Windows|Surfaces));
    CHECK(programCapabilities(Id::FileInfo,false)==(Basic|ReadFiles));
    CHECK(programCapabilities(Id::Ipc,false)==(Basic|Ipc|Shared|Sync));
    CHECK(programCapabilities(Id::Clipboard,false)==(Basic|Ipc|Shared)); CHECK(programCapabilities(Id::FileOps,false)==(Basic|Ipc|Shared|ReadFiles|WriteFiles));
    CHECK(programCapabilities(Id::Worker,false)==Basic && programCapabilities(Id::Probe,false)==Basic && programCapabilities(Id::Cpu,false)==Basic);
    CHECK(!activeTheme(Denied) && !activeTheme(BadArgument) && !activeTheme(ThemeStartup));
    CHECK(activeTheme(ThemeAurora) && activeTheme(ThemeMask));
    const Id services[]={Id::Taskbar,Id::DisplayServer,Id::WindowManager};
    const uint32_t expected[]={Basic|PanelService|Surfaces,Basic|DisplayService,Basic|WmService};
    for(unsigned i=0;i<3;++i){
        auto caps=programCapabilities(services[i],false);
        CHECK(caps==expected[i] && programCapabilities(services[i],true)==caps);
        CHECK(!os::module::independentProgram(services[i]) && !os::module::foregroundProgram(services[i]));
        for(auto e:entries)if(e.capability==Basic){
            bool safe=e.call==Call::Exit||e.call==Call::Current||e.call==Call::Log||e.call==Call::Version||e.call==Call::Capabilities;
            CHECK(serviceBasicAllowed(caps,e.call,false)==safe);
            CHECK(serviceBasicAllowed(caps,e.call,true)==(safe||(i==0&&(e.call==Call::LibraryOpen||e.call==Call::LibraryInfo||e.call==Call::ThemeState||e.call==Call::UiProfile||e.call==Call::UiReject||e.call==Call::UiIconRead))));
        }
    }
}
}
int main(){
    numbers();policy();
    namespace system=os::system;
    static_assert(system::compatible(system::ApiVersion,sizeof(system::Api)));
    static_assert(!system::compatible(system::ApiVersion+1,sizeof(system::Api)));
    static_assert(!system::compatible(system::ApiVersion,sizeof(system::Api)-1));
    static_assert(!system::statusWord(0xc0040000u) && system::statusWord(Denied));
    CHECK(system::valueResult(Denied).status==Denied && system::valueResult(Denied).value==0);
    CHECK(system::valueResult(0,NoPeer).status==NoPeer && system::valueResult(8).value==8);
    CHECK(system::flagResult(1,Interrupted)==Ok && system::flagResult(0,Interrupted)==Interrupted);
    CHECK(system::flagResult(Denied,Interrupted)==Denied && !(system::Features&system::Threads));
    CHECK(failed(OutOfMemory) && failed(WindowLimit) && failed(TaskLimit) && failed(InvalidImage) && !failed(Ok));
    CHECK(fileError(OutOfMemory)==os::Error::outOfMemory && fileError(BadAddress)==os::Error::invalid);
    CHECK(fileError(WindowLimit)==os::Error::busy && fileError(NoPeer)==os::Error::notFound);
    CHECK(apiError(OutOfMemory)!=apiError(WindowLimit) && apiError(WindowLimit)!=apiError(TaskLimit));
    std::puts("PASS ABI 32: frozen call ids/capabilities, wire layouts and typed API errors");
}
