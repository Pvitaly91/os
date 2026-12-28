#pragma once
#include "core/file_dialog.hpp"
#include "core/modal.hpp"
#include "apps/user_api.hpp"
#include "core/user_gui.hpp"
#include "core/user_gdi.h"
#include "core/api_error.hpp"

namespace os::user {
// Shared syscall adapter usable by any Ring 3 client (including portable apps).
// High-level system dialog API. The request is copied by the supervisor,
// and the calling task sleeps until the independent modal child terminates.
inline bool modalCopy(char* out,unsigned capacity,const char* text){
    unsigned i=0;if(text)for(;i<capacity && text[i];++i)out[i]=text[i];
    if(i==capacity)return false;out[i]=0;return true;
}
inline int showFileDialog(const FileDialogRequest& request,FileDialogResult& result,uint32_t* error=nullptr){
    ModalRequest q{};ModalResponse r{};q.kind=request.mode==FileSave?ModalSave:ModalOpen;
    result={};if(error)*error=Ok;
    if(!modalCopy(q.path,sizeof q.path,request.directory)||!modalCopy(q.name,sizeof q.name,request.name)||
       !modalCopy(q.filter,sizeof q.filter,request.filterLabel)||!modalCopy(q.extensions,sizeof q.extensions,request.extensions)){if(error)*error=BadArgument;return FileDialogError;}
    const ModalRunRequest call{address(&q),address(&r)};
    const auto rc=invoke(Call::ModalRun,address(&call));
    if(rc!=Ok || r.status==FileDialogError){if(error)*error=rc==Ok?Unavailable:rc;return FileDialogError;}
    if(r.status==FileDialogAccept){modalCopy(result.path,sizeof result.path,r.path);result.replace=r.option;}
    // Closing the dialog cancels it, never the owner.
    return r.status==FileDialogClosed?FileDialogCancel:r.status;
}
inline bool dialogFallbackAllowed(uint32_t rc){
    return rc==Unavailable || rc==OutOfMemory || rc==WindowLimit || rc==TaskLimit ||
           rc==Busy || rc==NoPeer || rc==InvalidImage;
}
inline int showOpenWith(const char* path,ModalResponse& result,uint32_t* error=nullptr){
    ModalRequest q{};q.kind=ModalOpenWith;result={};
    if(!modalCopy(q.path,sizeof q.path,path)){if(error)*error=BadArgument;return FileDialogError;}
    const ModalRunRequest call{address(&q),address(&result)};
    const auto rc=invoke(Call::ModalRun,address(&call));if(error)*error=rc;
    if(rc!=Ok)return FileDialogError;
    return result.status==FileDialogClosed?FileDialogCancel:result.status;
}
inline int chooseAssociationApplication(const char* key,const char* current,ModalResponse& result,uint32_t* error=nullptr){
    ModalRequest q{};q.kind=ModalChooseApplication;result={};
    if(!modalCopy(q.path,sizeof q.path,key)||!modalCopy(q.name,sizeof q.name,current)){if(error)*error=BadArgument;return FileDialogError;}
    const ModalRunRequest call{address(&q),address(&result)};
    const auto rc=invoke(Call::ModalRun,address(&call));if(error)*error=rc;
    if(rc!=Ok)return FileDialogError;
    return result.status==FileDialogClosed?FileDialogCancel:result.status;
}
inline uint32_t dialogDrives(){return invoke(Call::FileMask);}
inline uint32_t dialogList(const char* path,uint32_t first,FileInfo* rows,uint32_t capacity,ListResult* out){
    const ListRequest r{address(path),first,address(rows),capacity,address(out)};
    return invoke(Call::FileList,address(&r));
}
inline uint32_t dialogStat(const char* path,FileInfo* out){
    const StatRequest r{address(path),address(out)};
    return invoke(Call::FileStat,address(&r));
}
inline uint32_t dialogTicks(){return invoke(Call::Ticks);}
inline FileDialogHost fileDialogHost(void* context,int (*begin)(void*,GdiRect*),
                                      int (*present)(void*),int (*event)(void*,Pointer*)){
    return {context,begin,present,event,dialogDrives,dialogList,dialogStat,dialogTicks};
}
// Standard owned-window adapter: callers of Window API do not need to
// recreate a modal event loop or translate WindowEvent coordinates.
inline int windowFileDialog(UserGui& gui,UserGdi& gdi,WindowInfo& window,SurfaceView& surface,
                            const FileDialogRequest& request,FileDialogResult& result,bool fallback=false){
    if(!gui.fileDialog)return FileDialogError;
    struct Context {UserGdi& gdi;WindowInfo& win;SurfaceView& surface;bool fallback;} ctx{gdi,window,surface,fallback};
    const auto host=fileDialogHost(&ctx,
        [](void* ptr,GdiRect* rect)->int{
            auto& c=*static_cast<Context*>(ptr);
            if(surfaceAcquire(c.win.handle,c.surface)!=Ok)return 0;
            const GdiSurface target{reinterpret_cast<uint32_t*>(c.surface.address),c.surface.width,
                c.surface.height,c.surface.stride,c.surface.bytes/4};
            if(c.surface.width!=c.win.width || c.surface.height!=c.win.height || !c.gdi.surface(&target)){
                surfaceRelease(c.win.handle,c.surface.token);return 0;
            }
            *rect={0,0,int(c.win.width),int(c.win.height)};return 1;
        },
        [](void* ptr)->int{
            auto& c=*static_cast<Context*>(ptr);
            if(surfaceSubmit(c.win.handle,c.surface,{0,0,int(c.win.width),int(c.win.height)})!=Ok)return 0;
            if(c.fallback){log("FILE DIALOG FALLBACK READY\r\n");c.fallback=false;}return 1;
        },
        [](void* ptr,Pointer* p)->int{
            auto& c=*static_cast<Context*>(ptr);
            for(;;){
                WindowEvent e{};if(windowEvent(c.win.handle,e)!=Ok)return FileDialogWindowError;
                if(e.kind==WinClose)return e.key==K_ESC?K_ESC:e.key==K_F10?K_F10:FileDialogWindowClosed;
                if((e.kind==WinResize || e.kind==WinInputReset)){
                    if(windowInfo(c.win.handle,c.win)!=Ok)return FileDialogWindowError;
                    return K_WINDOW_REFRESH;
                }
                if(e.kind==WinPointer){
                    *p={};p->x=e.x;p->y=e.y;p->buttons=e.buttons;p->pressed=e.pressed;return K_POINTER;
                }
                if(e.kind==WinKey)return int(e.key);
            }
        });
    return gui.fileDialog(&host,&request,&result);
}
// Portable graphical apps can use this overload: normal independent dialog,
// then reuse their own already mapped surface if a child cannot initialize.
inline int showFileDialog(UserGui& gui,UserGdi& gdi,WindowInfo& win,SurfaceView& surface,
                          const FileDialogRequest& request,FileDialogResult& result){
    uint32_t rc;const int r=showFileDialog(request,result,&rc);
    if(r!=FileDialogError || !dialogFallbackAllowed(rc))return r;
    const int fallback=windowFileDialog(gui,gdi,win,surface,request,result,true);
    return fallback==FileDialogClosed?FileDialogCancel:fallback;
}
}
