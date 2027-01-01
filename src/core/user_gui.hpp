#pragma once
#include "core/gui_api.h"
#include "core/gdi_fx.h"
#include "core/user_calls.hpp"
#include "core/file_dialog.hpp"
#include "core/context_menu.hpp"

// All function pointers belong to the caller's own process. They are never
// sent to the supervisor. The geometry callback is a narrow window broker;
// it cannot choose another PID, a video plane or an arbitrary screen target.
#define OS_USER_GUI_ABI 3u
namespace os::user {
enum GuiClientOp : uint32_t { GuiOpen=1,GuiInput,GuiBegin,GuiPresent,GuiOverlay };
struct GuiClientHost {
    uint32_t abi,bytes;
    uint32_t (*geometry)(GuiClientOp,DocumentGeometry*);
    int (*clip)(GdiRect);
    int (*event)(Pointer*);
    unsigned (*count)();
    void (*close)();
};
using FileIconDraw=void (*)(int x,int y,int kind,int size,bool link);
constexpr uint32_t GuiFxHost=4;
struct GuiClientHostFx {
    GuiClientHost base;
    const GdiDecor* decor;
    FileIconDraw* fileIcon;
};
// DialogStep allows a client using its own WindowEvent/WindowPresent loop
// to use the same controls without a document window broker.
enum GuiDialogResult : int { GuiNoChange=-1,GuiRedraw=-2 };
struct UserGui {
    uint32_t abi,bytes;
    OsGui ui;
    int (*hit)(GdiRect,int,int);
    int (*dialogStep)(const GuiWindow*,TuiDialog*,int,const Pointer*);
    FileDialogFn fileDialog;
    const menu::Api* contextMenu;
};
using UserGuiStart=int (*)(const OsGdi*,const GuiClientHost*,UserGui*);
inline bool userGuiValid(const UserGui& g) {
    return g.abi==OS_USER_GUI_ABI && g.bytes==sizeof(g) && gui_valid(&g.ui) && g.hit && g.dialogStep && g.fileDialog &&
        menu::valid(g.contextMenu);
}
}
extern "C" int gui_main(const OsGdi*,const os::user::GuiClientHost*,os::user::UserGui*);
