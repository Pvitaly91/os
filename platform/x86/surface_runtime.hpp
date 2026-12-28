#pragma once
#include "core/program.hpp"
#include "core/user_calls.hpp"
namespace os::x86 {
struct SurfaceLease {
    uint32_t token,width,height,allocations,submits,partial,pixels,legacy;
    uint32_t directSubmits,directPixels,uploadPixels,materializedPixels;
    const Display* device;
    unsigned plane;
    bool synced;
};
uint32_t acquireSurfaceBuffer(SurfaceLease&,uint32_t w,uint32_t h,bool conserve,bool overlay,user::SurfaceView&);
uint32_t presentScreenSurface(SurfaceLease&,const app::Services&,GdiRect,const user::SurfaceSubmitRequest&);
void detachSystemSurface(SurfaceLease&,uint32_t pid,const char* kind);
uint32_t acquireSurface(SurfaceLease&,const GuiWindow&,const app::Services&,bool document,bool overlay,user::SurfaceView&);
uint32_t submitSurface(SurfaceLease&,GuiWindow&,const app::Services&,bool retained,const user::SurfaceSubmitRequest&);
void clearSurfaceBinding(SurfaceLease&,bool preserve); uint32_t releaseSurface(SurfaceLease&,uint32_t token);
void detachSurface(SurfaceLease&,uint32_t pid);
}
