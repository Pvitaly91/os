#pragma once
#include "core/identity.hpp"
#include "core/user_calls.hpp"

namespace os::user {
// Single capability policy for the syscall broker and independent validation.
// `foreground` is derived from the scheduler, never provided by an application.
inline uint32_t programCapabilities(module::Id id,bool foreground) {
    using module::Id;
    if(module::panelProgram(id))return Basic|PanelService|Surfaces;
    if(module::displayProgram(id))return Basic|DisplayService;
    if(module::wmProgram(id))return Basic|WmService;
    if(module::clipboardProgram(id))return Basic|Ipc|Shared;
    if(id==Id::Preview)return Basic|Ipc|Shared|ReadFiles;
    if(module::fileOpsProgram(id))return Basic|Ipc|Shared|ReadFiles|WriteFiles;
    if(foreground && id==Id::Syscall)return ForegroundCaps;
    if(module::systemProgram(id)) {
        if(!foreground)return Basic;
        if(module::settingsClient(id))return Basic|UI|SystemUI|Documents|Surfaces|Ipc|Shared|
            (id==Id::TaskManager?Tasks:0u)|((id==Id::OtherConfig || id==Id::KeyboardConfig || id==Id::SystemInfo)?Devices:0u);
        return Basic|UI|SystemUI|Ipc|Shared|(id==Id::Home?ReadFiles|Tasks:Surfaces|ReadFiles|WriteFiles);
    }
    if(module::documentProgram(id))return Basic|ReadFiles|WriteFiles|Documents|Surfaces|Ipc|Shared;
    if(id==Id::Ipc)return Basic|Ipc|Shared|Sync;
    if(id==Id::TransferManager)return Basic|Ipc|Shared|Windows|Surfaces;
    if(id==Id::RecycleBin)return Basic|ReadFiles|Ipc|Shared|Windows|Surfaces;
    if(id==Id::Search)return Basic|ReadFiles|Shared|Windows|Surfaces;
    if(id==Id::AppManager)return Basic|ReadFiles|Shared|Windows|Surfaces;
    if(module::windowProgram(id))return Basic|Shared|Windows|Surfaces|((id==Id::External || id==Id::Dialog)?ReadFiles:0u)|(id==Id::External?Ipc:0u);
    if(id==Id::FileInfo)return Basic|ReadFiles;
    return module::userProgram(id)?Basic:0;
}
// Services cannot block on unrelated calls while holding an IPC snapshot.
inline bool uiClient(module::Id id,uint32_t caps){
    return (caps&Surfaces) && (module::panelProgram(id) || module::documentProgram(id) ||
        module::settingsClient(id) || id==module::Id::Desktop || module::windowProgram(id));
}
inline bool serviceBasicAllowed(uint32_t caps,Call call,bool activePanelDraw) {
    if(!(caps&(PanelService|DisplayService|WmService)))return true;
    return call==Call::Exit || call==Call::Log || call==Call::Current ||
        call==Call::Version || call==Call::Capabilities ||
        ((caps&PanelService) && activePanelDraw && (call==Call::LibraryOpen || call==Call::LibraryInfo || call==Call::ThemeState || call==Call::UiProfile || call==Call::UiReject || call==Call::UiIconRead));
}
}
