#pragma once
#include "core/user_calls.hpp"
#include "core/display.h"

namespace os::display_server {
using namespace user;
inline int lo(int a,int b){return a<b?a:b;}
inline int hi(int a,int b){return a>b?a:b;}
inline bool nonempty(DisplayRect r){return r.w>0 && r.h>0;}
inline bool inside(DisplayRect inner,DisplayRect outer) {
    return nonempty(inner) && inner.x>=outer.x && inner.y>=outer.y &&
           inner.x<=outer.x+outer.w && inner.y<=outer.y+outer.h &&
           inner.w<=outer.x+outer.w-inner.x && inner.h<=outer.y+outer.h-inner.y;
}
inline DisplayRect intersect(DisplayRect a,DisplayRect b) {
    const int x=hi(a.x,b.x),y=hi(a.y,b.y);
    return {x,y,hi(0,lo(a.x+a.w,b.x+b.w)-x),hi(0,lo(a.y+a.h,b.y+b.h)-y)};
}
inline bool overlaps(DisplayRect a,DisplayRect b){return nonempty(intersect(a,b));}
// Window backing rectangles use logical desktop coordinates. Their full
// extent can be off screen; only dirty/target rectangles must be visible.
inline bool layerBounds(DisplayRect r,int w,int h){
    return r.w>0 && r.h>0 && r.w<=w && r.h<=h &&
           r.x>=-w && r.y>=-h && r.x<w && r.y<h;
}
inline bool validRequest(const DisplayRequest& q) {
    if(!q.token || !q.width || !q.height || q.width>16384 || q.height>16384 || q.count>DisplayLayers)return false;
    const DisplayRect bounds{0,0,int(q.width),int(q.height)};
    if(!inside(q.dirty,bounds))return false;
    unsigned planes=0;
    for(unsigned i=0;i<q.count;++i) {
        const auto& l=q.layers[i];
        if(l.plane<SURFACE_WINDOW || l.plane>SURFACE_LAST_WINDOW ||
           !layerBounds(l.frame,bounds.w,bounds.h) || !layerBounds(l.source,bounds.w,bounds.h) || !overlaps(l.frame,bounds) ||
           l.frame.w!=l.source.w || l.frame.h!=l.source.h)return false;
        unsigned bit=1u<<(l.plane-SURFACE_WINDOW);
        if(planes&bit)return false;
        planes|=bit;
    }
    return true;
}
// Kernel validates the complete plan before any blit. Every pixel of dirty
// must be covered exactly once by its topmost visible source. No caller VA,
// arbitrary plane, out-of-bounds source or hidden pixel is authorized.
inline bool valid(const DisplayRequest& q,const DisplayResponse& r) {
    if(!validRequest(q) || r.token!=q.token || !r.count || r.count>DisplayBlits)return false;
    uint32_t area=0;
    for(unsigned i=0;i<r.count;++i) {
        const auto& c=r.commands[i];const DisplayRect target{c.x,c.y,c.w,c.h};
        if(!inside(target,q.dirty))return false;
        unsigned above=0;
        if(c.plane==SURFACE_BACKGROUND) {
            if(c.sx!=c.x || c.sy!=c.y)return false;
        } else {
            unsigned n=0;while(n<q.count && q.layers[n].plane!=c.plane)++n;
            if(n==q.count)return false;
            const auto& l=q.layers[n];
            if(!inside(target,l.frame) || c.sx!=l.source.x+c.x-l.frame.x ||
               c.sy!=l.source.y+c.y-l.frame.y)return false;
            above=n+1;
        }
        for(unsigned n=above;n<q.count;++n)if(overlaps(target,q.layers[n].frame))return false;
        for(unsigned n=0;n<i;++n) {
            const auto& b=r.commands[n];
            if(overlaps(target,{b.x,b.y,b.w,b.h}))return false;
        }
        area+=uint32_t(c.w)*uint32_t(c.h);
    }
    return area==uint32_t(q.dirty.w)*uint32_t(q.dirty.h);
}
// The broker splits large scenes into horizontal bands at layer edges.
// Each band has at most 2*DisplayLayers+1 visible horizontal fragments.
// The plan is independent of the pixel count or display format.
inline bool emit(DisplayResponse& r,uint32_t plane,DisplayRect target,int sx,int sy) {
    if(r.count==DisplayBlits)return false;
    r.commands[r.count++]={plane,sx,sy,target.x,target.y,target.w,target.h};return true;
}
inline bool paint(const DisplayRequest& q,DisplayResponse& r,DisplayRect dirty,unsigned depth) {
    if(!nonempty(dirty))return true;
    while(depth) {
        const auto& l=q.layers[--depth];const auto p=intersect(dirty,l.frame);
        if(!nonempty(p))continue;
        return emit(r,l.plane,p,l.source.x+p.x-l.frame.x,l.source.y+p.y-l.frame.y) &&
          paint(q,r,{dirty.x,dirty.y,dirty.w,p.y-dirty.y},depth) &&
          paint(q,r,{dirty.x,p.y+p.h,dirty.w,dirty.y+dirty.h-p.y-p.h},depth) &&
          paint(q,r,{dirty.x,p.y,p.x-dirty.x,p.h},depth) &&
          paint(q,r,{p.x+p.w,p.y,dirty.x+dirty.w-p.x-p.w,p.h},depth);
    }
    return emit(r,SURFACE_BACKGROUND,dirty,dirty.x,dirty.y);
}
inline bool plan(const DisplayRequest& q,DisplayResponse& r) {
    r.token=q.token;r.count=0;
    return validRequest(q) && paint(q,r,q.dirty,q.count);
}
}

namespace os::display_server {
using Compose = bool (*)(const user::DisplayRequest&,user::DisplayResponse&);
}
// Internal kernel/host backend hook; not part of the Ring 3 GUI table.
void gui_backend_composer(os::display_server::Compose);