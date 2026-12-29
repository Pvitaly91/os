#pragma once
#include "apps/user_api.hpp"
#include "core/conio_api.h"
#include "core/tui_api.h"
#include "core/user_gdi.h"
#include "core/user_gui.hpp"
#include "core/clipboard_api.hpp"
namespace os::user {
inline uint32_t libraryOpen(module::Id id,LibraryView& out,uint32_t abi=module::Abi) {
    const LibraryRequest r{uint32_t(id),abi,address(&out)};
    return invoke(Call::LibraryOpen,address(&r));
}
inline uint32_t libraryInfo(module::Id id,LibraryView& out,uint32_t abi=module::Abi) {
    const LibraryRequest r{uint32_t(id),abi,address(&out)};
    return invoke(Call::LibraryInfo,address(&r));
}
inline bool validLibrary(const LibraryView& v,module::Id id) {
    return v.module==uint32_t(id) && v.abi==module::Abi && v.base && v.entry>=v.base &&
        v.entry-v.base>=4096 && v.entry-v.base<v.readOnlyBytes &&
        v.readOnlyBytes<=v.bytes && v.privateBytes==v.bytes-v.readOnlyBytes && v.users>0;
}
inline bool openConio(const ConioHost& host,OsConio& out) {
    LibraryView v{};
    return libraryOpen(module::Id::Conio,v)==Ok && validLibrary(v,module::Id::Conio) &&
        reinterpret_cast<ConioStart>(v.entry)(&host,&out) && conio_valid(&out);
}
inline bool openGdi(const GdiHost* host,UserGdi& out) {
    LibraryView v{};out={OS_USER_GDI_ABI,sizeof(UserGdi)};
    return libraryOpen(module::Id::Gdi,v)==Ok && validLibrary(v,module::Id::Gdi) &&
        reinterpret_cast<UserGdiStart>(v.entry)(host,&out) && user_gdi_valid(&out);
}
inline bool openGui(const OsGdi& graphics,const GuiClientHost* host,UserGui& out) {
    LibraryView v{};out={OS_USER_GUI_ABI,sizeof(UserGui)};
    return libraryOpen(module::Id::Gui,v)==Ok && validLibrary(v,module::Id::Gui) &&
        reinterpret_cast<UserGuiStart>(v.entry)(&graphics,host,&out) && userGuiValid(out);
}
inline bool openTui(const OsConio& conio,OsTui& out) {
    LibraryView v{};out={OS_TUI_ABI,sizeof(OsTui)};
    return libraryOpen(module::Id::Tui,v)==Ok && validLibrary(v,module::Id::Tui) &&
        reinterpret_cast<TuiStart>(v.entry)(&conio,&out) && tui_valid(&out);
}
inline uint32_t openClipboard(clipboard::Api& out) {
    out={};
    if((invoke(Call::Capabilities)&(Ipc|Shared))!=(Ipc|Shared))return Denied;
    LibraryView v{};
    const auto rc=libraryOpen(module::Id::ClipboardLib,v);
    if(rc!=Ok)return rc;
    if(!validLibrary(v,module::Id::ClipboardLib))return InvalidImage;
    out={clipboard::LibraryAbi,sizeof(out)};
    return reinterpret_cast<clipboard::Start>(v.entry)(&out) && clipboard::validApi(out)?Ok:InvalidImage;
}
}
