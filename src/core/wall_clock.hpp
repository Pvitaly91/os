#pragma once
#include <stdint.h>

namespace os::clock {
// Minute-resolution hardware wall clock. Zero denotes unavailable data.
// The packed value fits the former unused desktop-selection word of PanelRequest.
inline constexpr uint32_t pack(unsigned year,unsigned month,unsigned day,unsigned hour,unsigned minute) {
    if(year<2000 || year>2127 || month<1 || month>12 || hour>23 || minute>59)return 0;
    const unsigned days=month==2?28+unsigned(year%4==0 && (year%100!=0 || year%400==0)):
        (month==4 || month==6 || month==9 || month==11?30:31);
    if(!day || day>days)return 0;
    return 0x80000000u | ((year-2000)<<20) | (month<<16) | (day<<11) | (hour<<6) | minute;
}
inline constexpr bool valid(uint32_t v) {
    return v && v==pack(2000+((v>>20)&127),(v>>16)&15,(v>>11)&31,(v>>6)&31,v&63);
}
inline void format(uint32_t v,char (&out)[17]) {
    const char placeholder[]="--:-- --.--.----";
    for(unsigned i=0;i<sizeof out;++i)out[i]=placeholder[i];
    if(!valid(v))return;
    auto pair=[&](unsigned i,unsigned n){out[i]=char('0'+n/10);out[i+1]=char('0'+n%10);};
    pair(0,(v>>6)&31);pair(3,v&63);pair(6,(v>>11)&31);pair(9,(v>>16)&15);
    const unsigned year=2000+((v>>20)&127);pair(12,year/100);pair(14,year%100);
}
}
