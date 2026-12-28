#pragma once
#include "core/user_calls.hpp"
namespace os::surface {
inline uint32_t bytes(uint32_t w,uint32_t h) {
    return w && h && w<=16384 && h<=16384 && h<=user::SharedMaxBytes/4/w ? w*h*4 : 0;
}
inline bool damage(const user::SurfaceSubmitRequest& r,uint32_t w,uint32_t h) {
    return bytes(w,h) && r.width==w && r.height==h && r.x<w && r.y<h &&
           r.w && r.h && r.w<=w-r.x && r.h<=h-r.y;
}
inline bool full(const user::SurfaceSubmitRequest& r) {
    return !r.x && !r.y && r.w==r.width && r.h==r.height;
}
}
