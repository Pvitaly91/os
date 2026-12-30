#pragma once
#include "core/gdi_api.h"
#include "core/ui_models.h"

#define OS_GUI_ABI 2u
typedef struct {
    GdiRect normal;
    int maximized;
} GuiPlacement;
typedef struct {
    GdiRect frame,initial,source,shown,desktopButton;
    GuiPlacement* placement;
    int width,height,barY,minW,minH,grabX,grabY,capture,cached;
    int pointerX,pointerY;
    unsigned accent;
    const char* title; // UTF-8, as used by filesystem paths
    unsigned managed,plane;
    unsigned geometryReported;
} GuiWindow;
 // A null title on an opened window selects a border-only popup.
static inline int gui_client_top(const GuiWindow* w){return w->title?28:1;}
static inline int gui_client_height(const GuiWindow* w){return w->frame.h-gui_client_top(w)-1;}
enum { GUI_PASS, GUI_HANDLED, GUI_CLOSE, GUI_MOVED, GUI_RESIZED, GUI_MAXIMIZED, GUI_RESTORED };
typedef struct {
    uint32_t abi,bytes;
    int (*open)(GuiWindow*,GuiPlacement*,VideoMode,unsigned,const char*,int,int);
    int (*input)(GuiWindow*,int,const Pointer*);
    void (*begin)(GuiWindow*);
    void (*present)(GuiWindow*);
    void (*button)(GdiRect,const char*,int);
    void (*dialog)(const GuiWindow*,const TuiDialog*);
    int (*readDialog)(const GuiWindow*,TuiDialog*);
    void (*host)(uint32_t (*)(),void (*)(const char*));
    unsigned (*count)();
    int (*owns)(uint32_t);
    int (*focused)(uint32_t);
    int (*route)(uint32_t,int,const Pointer*); // nonzero delivers to owner
    int (*pending)(uint32_t,Pointer*); // synthetic refresh / routed pointer
    int (*reserve)();
    void (*cancelReserve)();
    void (*remove)(uint32_t);
    void (*overlay)(GuiWindow*);
} OsGui;
typedef int (*GuiStart)(const OsGdi*,int (*)(Pointer*),OsGui*);
static inline int gui_valid(const OsGui* g) {
    return g && g->abi==OS_GUI_ABI && g->bytes==sizeof(*g) && g->open && g->input &&
           g->begin && g->present && g->button && g->dialog && g->readDialog && g->host && g->count && g->owns &&
           g->focused && g->route && g->pending && g->reserve && g->cancelReserve && g->remove && g->overlay;
}
#ifdef __cplusplus
extern "C"
#endif
int gui_backend_main(const OsGdi*,int (*)(Pointer*),OsGui*);
#ifdef __cplusplus
extern "C"
#endif
void gui_backend_commit_overlay(GuiWindow*);
#ifdef __cplusplus
extern "C"
#endif
void gui_backend_commit_damage(GuiWindow*,GdiRect);

#ifdef __cplusplus
void gui_backend_set_modal(uint32_t child,uint32_t parent);
#endif