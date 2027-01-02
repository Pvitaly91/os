#pragma once
#include "apps/user_api.hpp"
#include "core/conio_api.h"
#include "core/tui_api.h"
#include "core/user_gdi.h"
#include "core/user_gui.hpp"
#include "core/clipboard_api.hpp"
#include "apps/ui_theme.hpp"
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
// Each client owns its own table. LibraryOpen pins the read-only image until
// process exit. No service receives a callback or a pointer to the atlas.
inline UiFx effects{};
inline unsigned readUiIcon(unsigned id,char* data,unsigned capacity){
    uint32_t size=0;const UiIconRequest r{id,address(data),capacity,address(&size)};
    return invoke(Call::UiIconRead,address(&r))==Ok?size:0;
}
inline GdiDecor decoration{};
inline bool checkedEffects=false;
inline FileIconDraw fileIconDraw=nullptr;
inline const UiFx* openEffects() {
    if(checkedEffects)return uifx_valid(&effects)?&effects:nullptr;
    checkedEffects=true;
    if(!uiEnabled(invoke(Call::UiProfile)))return nullptr;
    LibraryView v{};
    if(libraryOpen(module::Id::UiFx,v)!=Ok)return nullptr;
    effects={OS_UIFX_ABI,sizeof(UiFx)};
    const auto inside=[&](auto fn){
        const auto p=reinterpret_cast<uint32_t>(fn);
        return p>=v.base && p-v.base>=4096 && p-v.base<v.readOnlyBytes;
    };
    if(validLibrary(v,module::Id::UiFx)){
        const auto start=reinterpret_cast<UiFxStart>(v.entry);
        const auto valid=[&](const UiFx& f){return uifx_valid(&f) && inside(f.glyph) &&
            inside(f.icon) && inside(f.corner) && inside(f.ease);};
        UiFx2 extended{{OS_UIFX_SVG_ABI,sizeof(UiFx2)}};
        if(start(&extended.base) && valid(extended.base) && inside(extended.configure) && inside(extended.stats)){
            extended.configure(readUiIcon);effects=extended.base;return &effects;
        }
        if(start(&effects) && valid(effects))return &effects;
    }
    effects={};invoke(Call::UiReject);return nullptr;
}
inline bool openGdi(const GdiHost* host,UserGdi& out) {
    LibraryView v{};out={OS_USER_GDI_ABI,sizeof(UserGdi)};
    if(libraryOpen(module::Id::Gdi,v)!=Ok || !validLibrary(v,module::Id::Gdi))return false;
    const auto start=reinterpret_cast<UserGdiStart>(v.entry);
    app::theme::decor=nullptr;
    if(const auto* fx=openEffects()){
        GdiHostFx req{{OS_GDI_FX_HOST,sizeof(GdiHostFx),host?host->fill:nullptr,host?host->text:nullptr},fx,&decoration};
        if(start(&req.base,&out) && user_gdi_valid(&out) && gdi_decor_valid(&decoration)){
            app::theme::decor=&decoration;
            return true;
        }
        effects={};invoke(Call::UiReject);out={OS_USER_GDI_ABI,sizeof(UserGdi)};
    }
    return start(host,&out) && user_gdi_valid(&out);
}
inline bool openGui(const OsGdi& graphics,const GuiClientHost* host,UserGui& out) {
    LibraryView v{};out={OS_USER_GUI_ABI,sizeof(UserGui)};
    GuiClientHostFx req{host?*host:GuiClientHost{},app::theme::decor,&fileIconDraw};
    req.base.abi=GuiFxHost;req.base.bytes=sizeof(req);
    return libraryOpen(module::Id::Gui,v)==Ok && validLibrary(v,module::Id::Gui) &&
        reinterpret_cast<UserGuiStart>(v.entry)(&graphics,&req.base,&out) && userGuiValid(out) && fileIconDraw;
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
