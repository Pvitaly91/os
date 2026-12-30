#pragma once
#include "core/display.h"

namespace os::app::settings {
// Pixel geometry determines the aspect ratio. No stretching is performed.
enum Ratio : unsigned { All, Standard, Square, Wide, WideTall, UltraWide, Other, RatioCount };
inline Ratio ratio(VideoMode m) {
    if(m.width*3==m.height*4)return Standard;
    if(m.width*4==m.height*5)return Square;
    if(m.width*9==m.height*16)return Wide;
    if(m.width*10==m.height*16)return WideTall;
    if(m.width*9==m.height*21)return UltraWide;
    return Other;
}
inline const char* ratioName(Ratio r) {
    static const char* const names[]={"All ratios","4:3","5:4","16:9","16:10","21:9","Other"};
    return names[r];
}
inline unsigned matches(const VideoMode* modes,unsigned count,Ratio filter,unsigned* indices) {
    unsigned n=0;
    for(unsigned i=0;i<count;++i)
        if(filter==All || ratio(modes[i])==filter)indices[n++]=i;
    return n;
}
}
