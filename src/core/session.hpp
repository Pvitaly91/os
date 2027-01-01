#pragma once
#include "core/program.hpp"
#include "core/user_calls.hpp"
#include "core/driver_manager.hpp"

namespace os {
// The platform supplies its own executable loader and boot devices.
// No target address, instruction set, FAT or port access in the session loop.
using Code = void (*)();
struct TaskRuntime {
    app::TaskApi api;
    app::Action (*run)(const app::Services*,app::Session&);
    void (*critical)(bool);
    void (*log)(const char*);
    app::PanelMain panel;
    void (*stopPanel)();
    bool (*compose)(const user::DisplayRequest&,user::DisplayResponse&);
    void (*stopDisplay)();
    bool (*windowPolicy)(const user::WmRequest&,user::WmResponse&);
    void (*stopWm)();
    uint32_t (*launchDesktop)(module::Id,const app::Session&);
    bool (*refreshTaskMonitor)(bool consume);
    int (*pendingInput)(Pointer*);
    bool (*storageBusy)();
    bool (*dismissApplications)();
};
struct Platform {
    Code (*load)(Files&,module::Id);
    void (*log)(const char*);
    void (*beforeInput)();
    const OsMemory* appMemory;
    const OsMemory* videoMemory;
    const TaskRuntime* tasks;
    const OsInterrupts* interrupts;
    int (*mapMmio)(uint32_t,uint32_t);
    uint32_t (*wallClock)();
    uint32_t (*loadStatus)();
    // Optional inventory hooks; the portable session does not access hardware.
    void (*driverStatus)(const driver::Record&,bool);
    void (*mountedDevices)();
    uint32_t (*matchDriver)(const driver::Spec&);
    bool (*driverResources)(const driver::Spec&,uint32_t);
    bool (*claimDma)(module::Id,uint32_t,uint32_t,uint32_t);
    void (*releaseDma)(uint32_t);
    const UsbHostApi* usbHost;
    bool (*usbBound)(uint32_t);
    bool (*usbDetach)(uint32_t);
    int (*mapOwnedMmio)(uint32_t,uint32_t,uint32_t);
    int (*pollUsbInput)(Pointer*);
    bool (*usbInputReady)(); bool (*usbMousePresent)(); unsigned (*usbPointerFlags)();
    void (*cancelPower)();
    const BootFramebuffer* firmwareDisplay;
    driver::Attempt (*bootDriver)(const driver::Spec&,uint32_t);
};
struct DriveMount { char letter; Volume* volume; };
driver::Catalog driverCatalog();
bool driverRecord(uint32_t index,driver::Record&);
uint32_t configureDriver(const driver::SetRequest&);
void stopDriverHardware();
void disconnectDriver(uint32_t deviceId);
void reconcileDrivers(bool allowStart);
uint32_t panelClock();
bool windowInputReady();
int pollWindowInput(uint32_t pid,Pointer& pointer);
void windowCursor(bool show);
void desktopSelection(unsigned cursor);
bool persistPreferences(const app::Preferences&,bool retry=false);
bool preferencesSaveFailed();
unsigned themeState();
unsigned uiProfile();
bool selectUiProfile(unsigned next);
void uiFallback(const char* reason);
void refreshTheme();
const char* settingsCatalog();
const user::AssociationSnapshot& associationSnapshot();
bool resolveAssociation(const char* name,Path& target);
uint32_t fileRevision();
uint32_t fileChangesSince(uint32_t since,uint32_t mask);
bool tryFileWatchSnapshot(uint32_t since,uint32_t mask,user::FileWatchResult&);
uint32_t saveAssociations(const user::AssociationSnapshot&);
const user::AppRegistrySnapshot& appRegistrySnapshot();
uint32_t saveAppRegistry(const user::AppRegistrySnapshot&);
Error openDesktopItem(const app::Storage&,app::Session&,const Path&,bool,app::Action&);
unsigned taskRefreshTicks();
bool sameOpenFile(const Path&,const Path&);
Files* kernelFiles(); // kernel worker only; caller reserves storage domains
Error publishConcurrentFileChange(const Path&,Error);
Error documentVersion(const Path&,FileVersion&);
Error documentReadVersion(const Path&,void*,size_t,size_t&,FileVersion&);
Error documentSaveVersion(const Path&,const void*,size_t,const FileVersion*,FileVersion&,Error*);
Error documentSameFile(const Path&,const Path&,bool&);
Error fileTransfer(const Path&,const Path&,TransferPhase,bool,bool,TransferState&);
Error fileMutation(const Path&,const Path*,bool,FileSize,MutationIntent=MutationIntent::Ordinary);
Error mountRemovable(char,Volume&);
uint32_t removableDriveMask();
Error detachRemovable(char);
int runSession(const Platform&,const DriveMount*,size_t count);
}

