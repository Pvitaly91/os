#pragma once
#include "apps/desktop.hpp"
namespace os::app::settings {
// Binary memory units with two decimals, including sub-MiB processes.
inline char* mib(char* out,uint32_t kib) {
    unsigned whole=kib/1024, fraction=((kib%1024)*100+512)/1024;
    if(fraction==100){++whole;fraction=0;}
    out=desktop::number(out,whole);*out++='.';
    *out++=char('0'+fraction/10);*out++=char('0'+fraction%10);
    return out;
}
}
