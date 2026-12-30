#include "surface_runtime.hpp"
#include "core/surface.hpp"
#include "shared_runtime.hpp"
#include "physical.hpp"
#include "task_runtime.hpp"
#include "machine.h"
#include <string.h>
namespace os::x86 {
using namespace user;
void clearSurfaceBinding(SurfaceLease& l,bool preserve) {
    if(!l.device)return;
    l.device->clearClient(l.plane,preserve);
    if(preserve)l.materializedPixels+=l.width*l.height;
    l.device=nullptr;l.plane=0;
}
uint32_t releaseSurface(SurfaceLease& l,uint32_t token) {
    if(!l.token || l.token!=token)return Denied;
    clearSurfaceBinding(l,true);
    const auto rc=sharedClose(token,true);
    if(rc==Ok){l.token=l.width=l.height=0;l.synced=false;}
    return rc;
}
uint32_t acquireSurfaceBuffer(SurfaceLease& l,uint32_t width,uint32_t height,bool document,bool overlay,SurfaceView& out) {
    const uint32_t bytes=surface::bytes(width,height);
    if(!bytes)return Unavailable;
    SharedRecord old{};
    const bool valid=l.token && sharedInfo(l.token,old,true)==Ok && old.owner==currentTask() && old.mapped==SharedReadWrite;
    if(valid && l.width==width && l.height==height) {
        if(overlay && !l.synced)return Unavailable;
        out={l.token,old.address,bytes,width,height,width};return Ok;
    }
    if(overlay)return Unavailable;
    if(document && l.token && releaseSurface(l,l.token)!=Ok)return Unavailable;
    MemoryStats st{};appMemory.stats(&st);
    // Avoid competing with retained windows, page tables and file buffers on small machines.
    if(document && (st.totalKiB<4096 || st.freeKiB<768+(bytes+1023)/1024))return Unavailable;
    const uint32_t token=sharedCreate(bytes,true);
    if(token>=0x80000000u)return token;
    SharedView v{};const auto rc=sharedMap(token,SharedReadWrite,v,true);
    if(rc!=Ok){sharedClose(token,true);return rc;}
    if(!document && valid) {
        const auto cols=width<l.width?width:l.width, rows=height<l.height?height:l.height;
        auto* dst=reinterpret_cast<uint32_t*>(v.address);
        const auto* src=reinterpret_cast<const uint32_t*>(old.address);
        for(unsigned y=0;y<rows;++y)memcpy(dst+y*width,src+y*l.width,cols*4);
    }
    if(l.token && releaseSurface(l,l.token)!=Ok){sharedClose(token,true);return Unavailable;}
    l.token=token;l.width=width;l.height=height;l.synced=false;++l.allocations;
    out={token,v.address,bytes,width,height,width};return Ok;
}
uint32_t acquireSurface(SurfaceLease& l,const GuiWindow& w,const app::Services& a,bool document,bool overlay,SurfaceView& out) {
    if(!w.cached || !w.managed || !a.display->uploadStride)return Unavailable;
    return acquireSurfaceBuffer(l,w.frame.w-2,gui_client_height(&w),document,overlay,out);
}
uint32_t presentScreenSurface(SurfaceLease& l,const app::Services& a,GdiRect bounds,const SurfaceSubmitRequest& r) {
    if(!l.token || r.token!=l.token)return Denied;
    if(!surface::damage(r,l.width,l.height) || r.width!=unsigned(bounds.w) || r.height!=unsigned(bounds.h) ||
       (!l.synced && !surface::full(r)))return BadArgument;
    const auto* pixels=sharedSurfaceBacking(l.token,currentTask(),surface::bytes(r.width,r.height));
    if(!pixels)return Denied;
    if(!a.display->presentClient)return Unavailable;
    windowCursor(false);
    if(a.display->target && !a.display->target(SURFACE_SCREEN))return Unavailable;
    if(!a.display->presentClient(bounds.x+r.x,bounds.y+r.y,r.w,r.h,pixels+r.y*r.width+r.x,r.width))return Unavailable;
    l.synced=true;++l.submits;++l.directSubmits;l.pixels+=r.w*r.h;l.directPixels+=r.w*r.h;
    if(!surface::full(r))++l.partial;
    return Ok;
}
void detachSystemSurface(SurfaceLease& l,uint32_t pid,const char* kind) {
    if(l.token && pid==currentTask())releaseSurface(l,l.token);
    serial("SYSTEM SURFACE EXIT ");serial(kind);logNumber(" pid=",pid);logNumber(" alloc=",l.allocations);
    logNumber(" submit=",l.submits);logNumber(" partial=",l.partial);logNumber(" pixels=",l.pixels);logNumber(" legacy=",l.legacy);serial("\r\n");
    l={};
}
uint32_t submitSurface(SurfaceLease& l,GuiWindow& w,const app::Services& a,bool retained,const SurfaceSubmitRequest& r) {
    if(!l.token || l.token!=r.token)return Denied;
    if(!surface::damage(r,l.width,l.height) || r.width!=unsigned(w.frame.w-2) || r.height!=unsigned(gui_client_height(&w)) ||
       (!l.synced && !surface::full(r)))return BadArgument;
    if(!w.cached || !w.managed || !a.display->uploadStride)return Unavailable;
    const auto q=retained?w.source:w.frame;
    if(q.w!=w.frame.w || q.h!=w.frame.h || q.x<0 || q.y<0 || q.x+q.w>w.width || q.y+q.h>w.barY)return Unavailable;
    SharedRecord v{};const auto rc=sharedInfo(l.token,v,true);
    if(rc!=Ok)return rc;
    if(v.owner!=currentTask() || v.mapped!=SharedReadWrite || v.bytes!=surface::bytes(r.width,r.height))return Denied;
    windowCursor(false);
    const auto* backing=sharedSurfaceBacking(l.token,currentTask(),v.bytes);
    if(a.display->bindClient && a.display->clearClient && backing &&
       a.display->bindClient(w.plane,q.x+1,q.y+gui_client_top(&w),r.width,r.height,backing)) {
        l.device=a.display;l.plane=w.plane;++l.directSubmits;l.directPixels+=r.w*r.h;
    } else {
        clearSurfaceBinding(l,true);
        const auto* data=reinterpret_cast<const uint32_t*>(v.address)+r.y*r.width+r.x;
        a.gui->overlay(&w);
        const auto ok=a.display->uploadStride(q.x+1+r.x,q.y+gui_client_top(&w)+r.y,r.w,r.h,data,r.width);
        a.gdi->target(SURFACE_SCREEN);
        if(!ok)return Unavailable;
        l.uploadPixels+=r.w*r.h;
    }
    l.synced=true;++l.submits;l.pixels+=r.w*r.h;if(!surface::full(r))++l.partial;
    return Ok;
}
void detachSurface(SurfaceLease& l,uint32_t pid) {
    clearSurfaceBinding(l,false);
    if(l.token && pid==currentTask())releaseSurface(l,l.token);
    logNumber("ZERO COPY EXIT pid=",pid);logNumber(" direct=",l.directSubmits);
    logNumber(" avoidedPixels=",l.directPixels);logNumber(" uploadPixels=",l.uploadPixels);
    logNumber(" materializedPixels=",l.materializedPixels);serial("\r\n");
    logNumber("SURFACE EXIT pid=",pid);logNumber(" alloc=",l.allocations);logNumber(" submit=",l.submits);
    logNumber(" partial=",l.partial);logNumber(" pixels=",l.pixels);logNumber(" legacy=",l.legacy);serial("\r\n");
}
}
