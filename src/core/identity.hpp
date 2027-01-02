#pragma once
#include "core/devices.h"

namespace os::module {
constexpr uint32_t Abi = OS_MODULE_ABI;
enum class Role : uint32_t { Driver=1, Program, Panel, Library };
enum class Folder : uint8_t { Unknown, DRIVERS, LIBS, APPS, SYSTEM, TOOLS, SETTINGS, FILETYPES };
enum class Id : uint32_t {
#define OS_MODULE(id,symbol,name,role,address,folder) symbol=id,
#include "modules.def"
#undef OS_MODULE
    BootAhci=0x200, BootNvme=0x201, External=0x100 // portable Ring 3 applications, not installed system modules
};
// Installation location is separate from execution role and ABI identity.
constexpr Folder location(Id id) {
    switch(id) {
#define OS_MODULE(value,symbol,name,role,address,folder) case Id::symbol: return Folder::folder;
#include "modules.def"
#undef OS_MODULE
    }
    return Folder::Unknown;
}
// Only these libraries have a user-safe callback ABI and preserved fixups.
// Stable slots are architecture-local virtual addresses, never caller-supplied.
constexpr unsigned UserLibraryCount=13;
constexpr unsigned userLibrarySlot(Id id) {
    switch(id) {
    case Id::Conio:return 0;
    case Id::Tui:return 1;
    case Id::Gdi:return 2;
    case Id::Gui:return 3;
    case Id::ClipboardLib:return 4;
    case Id::SystemLib:return 5;
    case Id::Format:return 6;
    case Id::FmtTxt:return 7;
    case Id::FmtBmp:return 8;
    case Id::FmtPng:return 9;
    case Id::FmtJpeg:return 10;
    case Id::UiFx:return 11;
    case Id::FmtSvg:return 12;
    default:return UserLibraryCount;
    }
}
constexpr bool formatLibrary(Id id){return location(id)==Folder::FILETYPES;}
// Only these two legacy interfaces also have a supervisor entry point.
constexpr bool residentLibrary(Id id){return id==Id::Conio || id==Id::Tui;}
constexpr bool userLibrary(Id id) {return userLibrarySlot(id)<UserLibraryCount;}
// Independent programs never receive the foreground Session or display pointers.
inline bool windowProgram(Id id) {return id==Id::Window || id==Id::External || id==Id::Dialog || id==Id::TransferManager || id==Id::RecycleBin || id==Id::Search || id==Id::AppManager;}
inline bool independentProgram(Id id) { return id==Id::Worker || id==Id::Cpu || id==Id::Probe || id==Id::Ipc || id==Id::FileInfo || windowProgram(id); }
inline bool panelProgram(Id id) { return id==Id::Taskbar; }
inline bool displayProgram(Id id) { return id==Id::DisplayServer; }
inline bool wmProgram(Id id) { return id==Id::WindowManager; }
inline bool clipboardProgram(Id id) { return id==Id::Clipboard; }
inline bool fileOpsProgram(Id id) { return id==Id::FileOps; }
inline bool lazyService(Id id) {return clipboardProgram(id) || fileOpsProgram(id) || id==Id::Preview;}
// System service is not a publicly launchable independent application.
inline bool backgroundProgram(Id id) { return independentProgram(id) || panelProgram(id) || displayProgram(id) || wmProgram(id) || lazyService(id); }
inline bool documentProgram(Id id) {return id==Id::Manager || id==Id::Editor;}
constexpr bool settingsProvider(Id id) {return location(id)==Folder::SETTINGS;}
constexpr bool settingsClient(Id id) {return id==Id::Settings || settingsProvider(id);}
inline bool systemProgram(Id id) {return id==Id::Home || id==Id::Desktop || settingsClient(id);}
enum AppArt { FilesArt,EditorArt,SettingsArt,ShortcutArt,DisplayArt,MouseArt,KeyboardArt,InfoArt,OtherArt,TasksArt,AssociationArt,PhotoArt,DevicesArt,PowerArt,ArtCount };
struct AppMetadata {const char* name;int art;};
constexpr uint32_t AppPresentationTag=0x10000u;
inline constexpr Id presentedIcon(Id fallback,int art){
    return art>=0 && art<ArtCount?Id(AppPresentationTag|uint32_t(art)):fallback;
}
inline constexpr AppMetadata metadata(Id id){
    switch(id){
    case Id::Manager:return {"Files",FilesArt};
    case Id::Editor:return {"Editor",EditorArt};
    case Id::Settings:return {"Settings",SettingsArt};
    case Id::DisplayConfig:return {"Display",DisplayArt};
    case Id::MouseConfig:return {"Mouse",MouseArt};
    case Id::KeyboardConfig:return {"Keyboard",KeyboardArt};
    case Id::SystemInfo:return {"System info",InfoArt};
    case Id::OtherConfig:return {"Other",OtherArt};
    case Id::TransferManager:return {"File transfers",FilesArt};
    case Id::RecycleBin:return {"Recycle bin",FilesArt};
    case Id::Search:return {"File search",FilesArt};
    case Id::AppManager:return {"Applications",SettingsArt};
    case Id::TaskManager:return {"Task manager",TasksArt};
    case Id::AssociationConfig:return {"File types",AssociationArt};
    case Id::DeviceManager:return {"Devices",DevicesArt};
    case Id::PowerConfig:return {"Power",PowerArt};
    default:return {nullptr,-1};
    }
}
inline const char* settingsTitle(Id id){const auto m=metadata(id);return m.name?m.name:"Settings";}
#define OS_FOLDER_DRIVERS "DRIVERS"
#define OS_FOLDER_LIBS "LIBS"
#define OS_FOLDER_FILETYPES "LIBS\\FILETYPES"
#define OS_FOLDER_APPS "APPS"
#define OS_FOLDER_SYSTEM "SYSTEM"
#define OS_FOLDER_TOOLS "TOOLS"
#define OS_FOLDER_SETTINGS "APPS\\SETTINGS"
#define OS_MODULE_PATH(folder,name) "C:\\OS\\" OS_FOLDER_##folder "\\" name
inline bool userProgram(Id id) { return backgroundProgram(id) || id==Id::Syscall || documentProgram(id) || systemProgram(id); }
inline bool foregroundProgram(Id id) {
    if (backgroundProgram(id)) return false;
    switch (id) {
#define OS_MODULE(value,symbol,name,role,address,folder) case Id::symbol: return Role::role==Role::Program;
#include "modules.def"
#undef OS_MODULE
    }
    return false;
}
inline const char* filename(Id id) {
    if(id==Id::BootAhci)return "AHCI.BOOT";
    if(id==Id::BootNvme)return "NVME.BOOT";
    if(id==Id::External)return "USER.APP";
    switch (id) {
#define OS_MODULE(value,symbol,name,role,address,folder) case Id::symbol: return name;
#include "modules.def"
#undef OS_MODULE
    }
    return "";
}
// Stable module IDs/log labels use uppercase. The installed FAT name uses
// lowercase, encoded on disk by the image builder, not forced in directory UI.
inline void diskFilename(Id id,char (&out)[13]) {
    const char* p=filename(id);unsigned i=0;
    for(;i+1<sizeof out && p[i];++i)out[i]=p[i]>='A' && p[i]<='Z'?char(p[i]+32):p[i];
    out[i]=0;
}
}


