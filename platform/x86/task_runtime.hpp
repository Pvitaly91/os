#pragma once
#include "core/session.hpp"
#include "core/user_calls.hpp"
#include "core/modal.hpp"
#include "user_frame.hpp"

namespace os::x86 {
extern const TaskRuntime runtime;
uint32_t currentTask();
unsigned currentTaskSlot();
bool canRequestPower();
bool monitorFiles(unsigned mode);
bool initTasks();
uint32_t createTask(module::Id id,uint8_t* image,uint32_t bytes,Code entry,app::Session* windowSession=nullptr);
bool taskSlotAvailable();
uint32_t connectService(module::Id);
bool taskMetadata(uint32_t pid,user::ApplicationMetadataResult& result);
bool windowLauncher();
void windowOpened();
void windowLaunchFailure(uint32_t);
uint32_t modalOwner(uint32_t child);
uint32_t runModal(const user::ModalRequest&,user::ModalResponse&);
uint32_t readModal(user::ModalRequest&);
uint32_t replyModal(const user::ModalResponse&);
bool projectedField(int,int,int,unsigned,const char*);
int projectedEvent(Pointer*);
void updatePreferences(const app::Preferences&);
uint32_t startDocumentWindow(module::Id,bool fresh=false,bool transient=false);
uint32_t startSearchWindow(const Path&);
uint32_t startApplicationMenu();
uint32_t launchRegisteredApp(const Path&);
uint32_t revealSearchResult(const Path&,bool directory);
uint32_t startExternalWindow(const Path&,const Path&,bool transient=false);
uint32_t launchSettingsProvider(module::Id);
uint32_t windowOwner();
uint32_t settingsHosted();
uint32_t embedSettingsProvider(module::Id,unsigned);
uint32_t selectSettingsPage(unsigned);
bool projectedConsole();
void timerPreempt(uint32_t eip,uint32_t ticks,uint32_t cs);
bool remoteUserSlice(UserFrame&,uint32_t& faultAddress);
void schedulerCpuTicks(uint32_t& wall,uint32_t& busy);
struct UserContext {
    const app::Services* services;
    app::Session* session;
    module::Id program;
    uint32_t caps;
};
bool userContext(UserContext&);
__declspec(noreturn) void userExit(uint32_t status);
bool userSleep(uint32_t ticks);
bool userStopping();
bool storageCancellationRequested();
// Yield a storage continuation without retaining a physical reservation.
bool storageTransactionYield();
void observePnp(uint32_t revision);
void storageCall(bool enter);
bool acquireStorageGuard();
void storageLoaderCritical(bool enter);
void releaseStorageGuard();
bool runStorageWork(char drive,void(*run)(void*),void* context);
bool runCacheWork(void(*run)(void*),void* context);
bool waitIpc(uint32_t deadline,bool forever);
bool waitFileChange(uint32_t since,uint32_t mask,uint32_t deadline,bool forever);
void wakeIpc(uint32_t owner);
uint32_t waitSync();
void wakeSync(unsigned slot,uint32_t owner,uint32_t result);
bool userTarget(uint32_t owner,uint32_t capability);
bool userFault(uint32_t vector,uint32_t error,uint32_t address);
Code resumeEntry(module::Id program);
bool waitApplication(uint32_t pid,uint32_t deadline,bool forever);
bool waitScheduledInput(int (*ready)());
bool panelDrawActive();
uint32_t systemSurfaceCall(const UserContext&,user::Call,uint32_t,uint32_t,const user::SurfaceSubmitRequest*,user::SurfaceView*);
bool systemLegacyDraw();
uint32_t panelReceive(user::PanelRequest&);
uint32_t panelReply(const user::PanelResponse&);
uint32_t displayReceive(user::DisplayRequest&);
uint32_t displayReply(const user::DisplayResponse&);
uint32_t wmReceive(user::WmRequest&);
uint32_t wmReply(const user::WmResponse&);
void stopBackgroundTasks(bool includePanel=true);
bool tasksIdle();
}
