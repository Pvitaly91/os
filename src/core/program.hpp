#pragma once
#include "core/devices.h"
#include "core/conio_api.h"
#include "core/tui_api.h"
#include "core/gui_api.h"
#include "fs/files.hpp"
#include "core/identity.hpp"
#include "core/task_api.hpp"
#include "core/user_calls.hpp"

namespace os::app {
// Same-target C++17 value types, no shared CRT, heap, virtual objects or
// exceptions across the boundary. No callback may outlive its loaded image.
struct Browser {
    Path directory; // Empty path means the virtual list of mounted drives.
    unsigned cursor;
    Path selected;  // Original UTF-8 path for restoring selection and opening Editor.
    Path clipboard; // A file path, not its contents. Session-local, no disk writes on F5.
};
struct Preferences {
    unsigned accent, pointerSpeed, videoMode, startupGraphics;
    unsigned theme, startupTheme; // Only startupTheme is persisted.
};
struct Session {
    Browser browser;
    Preferences prefs;
    unsigned homeCursor;
    module::Id launchModule;
    Action caller;
    VideoMode mode; // zero width = native text session
    int pointerX,pointerY;
    const char* notice; // kernel-owned, valid until the foreground app returns
    GuiPlacement filesWindow,editorWindow;
    bool viewOnly; // valid only when Files hands a path to Editor via F3
    bool openAssociated; // one-shot desktop document dispatch via Files window
    bool prefsSaveFailed; // status of system settings persistence
    user::DesktopSelection desktop; // read-only retained desktop command snapshot
};
struct Storage {
    uint32_t (*mountedMask)();
    Error (*space)(char,Space&);
    Error (*list)(const Path&,Visitor,void*);
    Error (*mkdir)(const Path&);
    Error (*read)(const Path&,void*,size_t,size_t&,FileSize);
    Error (*stat)(const Path&,Entry&);
    Error (*copy)(const Path&,const Path&,Replace,Error*);
    Error (*save)(const Path&,const void*,size_t,Error*);
    const char* (*describe)(Error);
    Error (*create)(const Path&,const void*,size_t);
    Error (*remove)(const Path&);
};
struct Services;
struct ManagedPanel {
    uint32_t slots,focus;
    uint32_t owners[user::PanelSlots];
    user::PanelEntry entries[user::PanelSlots];
};
struct Bar {
    VideoMode mode;
    unsigned selected, accent;
    int clickX, clickY; // negative x draws, otherwise hit-test only
    Action program=Action::Shell;
    const ManagedPanel* managed=nullptr;
};
using PanelMain = int (*)(const Services*,Bar&);
void gui_backend_panel(bool (*render)(Bar&));
void gui_backend_clock(uint32_t time);
void gui_backend_launch_notice(const char*);
void gui_backend_desktop(void (*paint)(),bool fresh);
void gui_backend_desktop_launch(bool (*launch)(int,const Pointer*,bool));
void gui_backend_desktop_update(void (*paint)(),GdiRect oldItem,GdiRect newItem);
void gui_backend_refresh(uint32_t except=0);
void gui_backend_theme_changed(void (*paint)());
void gui_backend_file_changed();
bool gui_backend_file_pending(uint32_t owner);
bool gui_backend_theme_pending(uint32_t owner);
bool gui_backend_take_refresh(uint32_t owner);
void gui_backend_begin_color(GuiWindow*,unsigned);
void gui_backend_title(GuiWindow*,const char*);
bool gui_backend_restore_desktop();
struct Services {
    uint32_t abi, bytes;
    const Display* display;
    int (*event)(Pointer*);
    void (*log)(const char*);
    Storage fs;
    void (*tone)(unsigned);
    int (*link)();
    bool mouse;
    PanelMain panel;
    const OsConio* conio;
    const OsTui* tui;
    const OsGdi* gdi;
    const OsGui* gui;
    const OsMemory* memory; // blocks belong to this invocation of app_main
    ReadInterruptStats interruptStats; // read only, no driver registration
    const TaskApi* tasks;
};
inline bool wantsNativeWindow(VideoMode mode,module::Id program) {
    // Native GUI capability belongs to the application, never to its caller.
    // Settings is a native GUI client too; compact mode retains text.
    return (program==module::Id::Manager || program==module::Id::Editor || module::settingsClient(program))
        && mode.width>=640 && mode.height>=480;
}
inline bool wantsProjectedWindow(VideoMode mode,module::Id program) {
    return false;
}
inline bool nativeWindow(const Services& api,const Session& s,module::Id program) {
    return wantsNativeWindow(s.mode,program) && gdi_valid(api.gdi) && gui_valid(api.gui);
}
using ProgramMain = Action (*)(const Services*,Session&);
inline bool accepts(const Services* api) {
    return api && api->abi==OS_MODULE_ABI && api->bytes==sizeof(Services);
}
inline bool acceptsText(const Services* api) {
    return accepts(api) && conio_valid(api->conio) && tui_valid(api->tui);
}
inline Action returnFromApp(const Session& session) {
    return session.caller==Action::Settings ? Action::Settings : session.caller==Action::Shell ? Action::Shell :
           session.caller==Action::Home ? Action::Home : Action::Files;
}
// Reserved short-name per-volume recycle store; no FAT long-name alias.
inline bool recyclePath(const Path& path) {
    if(!path.drive() || path.root())return false;
    const char* s=path.text()+3;const char* r="RECYCLE";
    while(*r){char c=*s++;if(c>='a'&&c<='z')c-=32;if(c!=*r++)return false;}
    return !*s || *s=='\\';
}
inline bool systemPath(const Path& path) {
    const auto s=path.text();
    return path.drive()=='C' && (s[3]=='O'||s[3]=='o') && (s[4]=='S'||s[4]=='s')
        && (!s[5] || s[5]=='\\');
}
}



