#pragma once
#include "core/program.hpp"
#include "core/user_calls.hpp"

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
};
struct DriveMount { char letter; Volume* volume; };
uint32_t panelClock();
bool windowInputReady();
int pollWindowInput(uint32_t pid,Pointer& pointer);
void windowCursor(bool show);
void desktopSelection(unsigned cursor);
bool persistPreferences(const app::Preferences&,bool retry=false);
bool preferencesSaveFailed();
const char* settingsCatalog();
const user::AssociationSnapshot& associationSnapshot();
bool resolveAssociation(const char* name,Path& target);
uint32_t fileRevision();
uint32_t fileChangesSince(uint32_t since,uint32_t mask);
uint32_t saveAssociations(const user::AssociationSnapshot&);
const user::AppRegistrySnapshot& appRegistrySnapshot();
uint32_t saveAppRegistry(const user::AppRegistrySnapshot&);
Error openDesktopItem(const app::Storage&,app::Session&,const Path&,bool,app::Action&);
unsigned taskRefreshTicks();
bool sameOpenFile(const Path&,const Path&);
Error documentVersion(const Path&,FileVersion&);
Error documentReadVersion(const Path&,void*,size_t,size_t&,FileVersion&);
Error documentSaveVersion(const Path&,const void*,size_t,const FileVersion*,FileVersion&,Error*);
Error documentSameFile(const Path&,const Path&,bool&);
Error fileTransfer(const Path&,const Path&,TransferPhase,bool,bool,TransferState&);
Error fileMutation(const Path&,const Path*,bool,FileSize);
int runSession(const Platform&,const DriveMount*,size_t count);
}

