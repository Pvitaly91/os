#include "core/user_gui.hpp"
#include "edit_field.h"
#include "file_dialog.hpp"
#include "context_menu.hpp"
#include "apps/ui_theme.hpp"
#include "apps/file_icons.hpp"
#include <stddef.h>
#if defined(_M_IX86) && !defined(_WIN32)
#include "apps/user_api.hpp"
#endif

namespace {
using namespace os::user;
using Rect=GdiRect;
// Private writable library state, never a supervisor pointer.
const OsGdi* g;
GuiClientHost host{};
bool broker,modalPainted;
void syncTheme(){
#if defined(_M_IX86) && !defined(_WIN32)
    os::app::theme::select(activeTheme(invoke(Call::ThemeState)));
#endif
}
int minOf(int a,int b){return a<b?a:b;}
int maxOf(int a,int b){return a>b?a:b;}

// Managed dialogs share the document's coordinate system, even when the
// user has dragged part of its title bar outside the screen.
bool visibleOrigin(int x,int y,int width){return x>=100-width && y>=-8;}
bool apply(GuiWindow& w,const DocumentGeometry& d) {
    if(!w.placement || d.w<2 || d.h<30 || d.w>w.width || d.h>w.barY ||
       d.cached>1 || d.managed>1 || d.maximized>1)return false;
    if(d.managed){
        if(!visibleOrigin(d.x,d.y,d.w) || d.x>w.width-100 || d.y>w.barY-24)return false;
    }else if(d.x<0 || d.y<0 || d.x>w.width-d.w || d.y>w.barY-d.h)return false;
    if(!host.clip({d.x+1,d.y+28,d.w-2,d.h-29}))return false;
    w.frame={d.x,d.y,d.w,d.h};w.source={d.sourceX,d.sourceY,d.sourceW,d.sourceH};
    w.cached=d.cached;w.managed=d.managed;w.capture=d.capture;w.placement->maximized=d.maximized;
    return true;
}
bool transfer(GuiClientOp op,GuiWindow* w) {
    if(!broker || !w)return false;
    DocumentGeometry d{};
    return host.geometry(op,&d)==Ok && apply(*w,d);
}
int open(GuiWindow* w,GuiPlacement* p,VideoMode mode,unsigned accent,const char* title,int minW,int minH) {
    if(!broker || !w || !p || !title || mode.width<640 || mode.height<480 ||
       mode.width>16384 || mode.height>16384 || minW<220 || minH<210 ||
       unsigned(minW)>mode.width || unsigned(minH)>mode.height-32)return 0;
    *w={};w->placement=p;w->width=int(mode.width);w->height=int(mode.height);w->barY=w->height-32;
    w->minW=minW;w->minH=minH;w->title=title;w->accent=accent;
    if(transfer(GuiOpen,w))return 1;
    w->placement=nullptr;return 0;
}
int input(GuiWindow* w,int,const Pointer*) {
    if(!broker || !w)return GUI_HANDLED;
    DocumentGeometry d{};
    const auto rc=host.geometry(GuiInput,&d);
    if(rc>GUI_RESTORED || (d.w && !apply(*w,d)))return GUI_HANDLED;
    return int(rc);
}
void begin(GuiWindow* w){syncTheme();transfer(GuiBegin,w);modalPainted=false;}
void present(GuiWindow* w){transfer(GuiPresent,w);}
void overlay(GuiWindow* w){transfer(GuiOverlay,w);}
void button(Rect r,const char* text,int active) {
    if(!text || r.w<10 || r.h<12 || r.w>16384 || r.h>16384 ||
       r.x< -16384 || r.x>16384 || r.y< -16384 || r.y>16384)return;
    os::app::theme::buttonBox(g->fill,r.x,r.y,r.w,r.h,active!=0);
    g->label(r.x+5,r.y+(r.h-GUI_FONT_H)/2,r.w-10,active?os::app::theme::TextPrimary:os::app::theme::TextDisabled,text);
}
int hit(Rect r,int x,int y){return r.contains(x,y);}
struct Prompt {
    Rect r,cancel,accept,inspect,box;
    explicit Prompt(Rect w) {
        const int width=minOf(w.w-30,460);
        r={w.x+(w.w-width)/2,w.y+maxOf(28,(w.h-166)/2),width,166};
        cancel={r.x+r.w-80,r.y+r.h-30,72,23};
        accept={cancel.x-104,cancel.y,96,cancel.h};
        inspect={r.x+12,cancel.y,116,cancel.h};
        box={r.x+12,r.y+72,r.w-24,30};
    }
};
bool valid(const GuiWindow* w,const TuiDialog* p) {
    if(!w || !p || !p->title || !p->message || !p->action ||
       (p->flags&~(TUI_INSPECT_PATH|TUI_ALLOW_POWER)) || (p->acceptFocused!=0 && p->acceptFocused!=1))return false;
    const auto r=w->frame;
    if(r.w<220 || r.h<210 || r.w>16384 || r.h>16384 ||
       r.x>16384-r.w || r.y>16384-r.h)return false;
    if(w->managed ? !visibleOrigin(r.x,r.y,r.w) : (r.x<0 || r.y<0))return false;
    unsigned n=0;
    return !p->edit || (p->edit->capacity<=MaxPath && edit_length(p->edit,&n) &&
                       (p->edit->singleName==0 || p->edit->singleName==1));
}
bool paintDialog(const GuiWindow* win,const TuiDialog* p) {
    if(!valid(win,p))return false;
    GuiWindow w=*win;
    if(broker && !transfer(GuiOverlay,&w))return false;
    const Prompt l(w.frame);
    const Rect r=l.r;
    g->paint({r.x+4,r.y+4,r.w,r.h},0x6f8798);
    g->paint(r,os::app::theme::WindowBorder);g->paint({r.x+1,r.y+26,r.w-2,r.h-27},os::app::theme::WindowBody);
    os::app::theme::gradientV(g->fill,r.x+1,r.y+1,r.w-2,25,os::app::theme::WindowTitleTop,os::app::theme::WindowTitleBot);
    os::app::theme::hline(g->fill,r.x+1,r.y+1,r.w-2,os::app::theme::WindowTitleLine);
    g->caption(r.x+9,r.y+8,r.w-18,os::app::theme::WindowTitleText,p->title);
    g->caption(r.x+12,r.y+43,r.w-24,os::app::theme::TextPrimary,p->message);
    if(p->detail)g->label(r.x+12,r.y+65,r.w-24,os::app::theme::TextMuted,p->detail);
    unsigned n;
    if(edit_length(p->edit,&n)) {
        Rect b=l.box;g->paint(b,os::app::theme::InputBg);
        os::app::theme::outline(g->fill,b.x,b.y,b.w,b.h,os::app::theme::BorderSoft);
        unsigned start=first_cell(p->edit,(b.w-12)/GUI_FONT_W);
        g->caption(b.x+6,b.y+10,b.w-12,os::app::theme::TextPrimary,p->edit->data+start);
        g->fill(b.x+6+int(p->edit->cursor-start)*GUI_FONT_W,b.y+25,8,1,os::app::theme::SelectedRowBar);
    }
    button(l.cancel,"Cancel",1);button(l.accept,p->action,1);
    Rect focus=p->acceptFocused?l.accept:l.cancel;
    g->fill(focus.x+2,focus.y+focus.h-3,focus.w-4,2,os::app::theme::SelectedRowBar);
    if(p->flags&TUI_INSPECT_PATH)button(l.inspect,"Full path F2",1);
    return !broker || transfer(GuiPresent,&w);
}
void dialog(const GuiWindow* w,const TuiDialog* p){modalPainted=paintDialog(w,p);}
int dialogStep(const GuiWindow* w,TuiDialog* p,int k,const Pointer* pt) {
    if(!valid(w,p))return TUI_CANCEL;
    const Prompt l(w->frame);
    if(k==K_ESC || (!p->edit && (k=='n'||k=='N')))return TUI_CANCEL;
    if(k==K_ENTER)return p->acceptFocused?TUI_ACCEPT:TUI_CANCEL;
    if(k==K_F10 && (p->flags&TUI_ALLOW_POWER))return TUI_POWER;
    if(!p->edit && (k=='y'||k=='Y'))return TUI_ACCEPT;
    if(k==K_F2 && (p->flags&TUI_INSPECT_PATH))return TUI_INSPECT;
    if(k==K_WINDOW_REFRESH)return GuiRedraw;
    if(k==K_POINTER) {
        if(!pt || !(pt->pressed&1))return GuiNoChange;
        Rect close{w->frame.x+w->frame.w-30,w->frame.y+4,26,21};
        if(l.cancel.contains(pt->x,pt->y) || close.contains(pt->x,pt->y))return TUI_CANCEL;
        if(l.accept.contains(pt->x,pt->y))return TUI_ACCEPT;
        if((p->flags&TUI_INSPECT_PATH) && l.inspect.contains(pt->x,pt->y))return TUI_INSPECT;
        unsigned n;
        if(!p->edit || !l.box.contains(pt->x,pt->y) || !edit_length(p->edit,&n))return GuiNoChange;
        p->edit->cursor=minOf(int(n),int(first_cell(p->edit,(l.box.w-12)/GUI_FONT_W))+maxOf(0,pt->x-l.box.x-6)/GUI_FONT_W);
        p->acceptFocused=1;
    } else if(k==K_TAB)p->acceptFocused=!p->acceptFocused;
    else if(!p->edit && (k==K_LEFT || k==K_RIGHT))p->acceptFocused=k==K_LEFT;
    else if(!p->edit || !edit_key(p->edit,k))return GuiNoChange;
    return GuiRedraw;
}
int readDialog(const GuiWindow* w,TuiDialog* p) {
    if(!broker || !valid(w,p))return TUI_CANCEL;
    if(!modalPainted && !paintDialog(w,p))return TUI_CANCEL;
    modalPainted=false;
    for(;;) {
        Pointer pt{};const int key=host.event(&pt);
        if(key<0)return TUI_CANCEL;
        const int result=dialogStep(w,p,key,&pt);
        if(result>=0)return result;
        if(result==GuiRedraw && !paintDialog(w,p))return TUI_CANCEL;
    }
}
// No supervisor plane, focus broker, routing, or reservation is exposed.
void noHost(uint32_t (*)(),void (*)(const char*)){}
int noOwner(uint32_t){return 0;}
int noRoute(uint32_t,int,const Pointer*){return 0;}
int noPending(uint32_t,Pointer*){return 0;}
int noReserve(){return 0;}
void noCancel(){}
unsigned count(){return broker?host.count():0;}
void close(uint32_t){if(broker)host.close();}
int chooseFile(const FileDialogHost* h,const FileDialogRequest* q,FileDialogResult* r){return fileDialog(h,q,r,*g);}
void fileIcon(int x,int y,int kind,int size,bool link){
    if(size<int(UIFX_ICON_MIN) || size>int(UIFX_ICON_MAX))return;
    os::app::icons::drawFileIcon(g->fill,x,y,os::app::icons::FileIcon(kind),size,link);
}
void menuDraw(const os::menu::State* state){os::menu::impl::draw(state,*g);}
const os::menu::Api menuApi{os::menu::Abi,sizeof(os::menu::Api),
    os::menu::impl::open,menuDraw,os::menu::impl::step,os::menu::impl::dismiss};
}
extern "C" int gui_main(const OsGdi* graphics,const GuiClientHost* h,UserGui* out) {
    constexpr auto v2Bytes=sizeof(UserGui)-sizeof(const os::menu::Api*);
    const bool legacy=out && out->abi==1 && out->bytes==v2Bytes-sizeof(FileDialogFn);
    const bool v2=out && out->abi==2 && out->bytes==v2Bytes;
    if(!gdi_valid(graphics) || !out || (!legacy && !v2 && (out->abi!=OS_USER_GUI_ABI || out->bytes!=sizeof(*out))))return 0;
    const GuiClientHostFx* ex=nullptr;
    if(h && h->abi==GuiFxHost && h->bytes==sizeof(GuiClientHostFx)){
        ex=reinterpret_cast<const GuiClientHostFx*>(h);
        if(!ex->fileIcon || (ex->decor && !gdi_decor_valid(ex->decor)))return 0;
        if(!h->geometry && !h->clip && !h->event && !h->count && !h->close)h=nullptr;
    }else if(h && ((h->abi!=1 && h->abi!=2 && h->abi!=OS_USER_GUI_ABI) || h->bytes!=sizeof(*h)))return 0;
    if(h && (!h->geometry || !h->clip || !h->event || !h->count || !h->close))return 0;
    os::app::theme::decor=ex?ex->decor:nullptr;
    if(ex)*ex->fileIcon=fileIcon;
    syncTheme();
    g=graphics;host=h?*h:GuiClientHost{};broker=h!=nullptr;modalPainted=false;
    const UserGui table{OS_USER_GUI_ABI,sizeof(*out),
        {OS_GUI_ABI,sizeof(OsGui),open,input,begin,present,button,dialog,readDialog,noHost,
         count,noOwner,noOwner,noRoute,noPending,noReserve,noCancel,close,overlay},hit,dialogStep,chooseFile,&menuApi};
    if(legacy || v2){out->ui=table.ui;out->hit=table.hit;out->dialogStep=table.dialogStep;if(v2)out->fileDialog=table.fileDialog;}
    else *out=table;
    return 1;
}
