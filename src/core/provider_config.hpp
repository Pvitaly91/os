#pragma once
#include "core/settings_config.hpp"
#include <string.h>

namespace os::app::config {
enum Part { DisplayPart,MousePart,KeyboardPart,InfoPart,OtherPart,TasksPart,PartCount };
inline constexpr const char* names[PartCount]={"display.cfg","mouse.cfg","keyboard.cfg","sysinfo.cfg","other.cfg","taskmgr.cfg"};
inline constexpr const char* paths[PartCount]={"C:\\OS\\Configs\\display.cfg","C:\\OS\\Configs\\mouse.cfg","C:\\OS\\Configs\\keyboard.cfg","C:\\OS\\Configs\\sysinfo.cfg","C:\\OS\\Configs\\other.cfg","C:\\OS\\Configs\\taskmgr.cfg"};
inline constexpr char CatalogHeader[]="Version=2\n";
inline bool catalogueStart(const char* text,unsigned n,unsigned& at) {
    constexpr char version[]="Version=2";if(n<sizeof version || memcmp(text,version,sizeof version-1))return false;
    at=sizeof version-1;if(at<n && text[at]=='\r')++at;
    if(at>=n || text[at++]!='\n' || n-at>=CatalogCapacity)return false;
    for(unsigned i=at;i<n;++i)if(!text[i])return false;
    return true;
}
inline bool literal(const char* data,unsigned n,unsigned& at,const char* s) {
    const auto len=unsigned(strlen(s));if(n-at<len || memcmp(data+at,s,len))return false;
    at+=len;return true;
}
inline bool newline(const char* data,unsigned n,unsigned& at) {
    if(at<n && data[at]=='\r')++at;return at<n && data[at++]=='\n';
}
inline bool number(const char* data,unsigned n,unsigned& at,const char* name,unsigned& value) {
    if(!literal(data,n,at,name) || at==n || data[at]<'0' || data[at]>'9')return false;
    value=0;while(at<n && data[at]>='0' && data[at]<='9'){if(value>100000)return false;value=value*10+unsigned(data[at++]-'0');}
    return newline(data,n,at);
}
inline bool decodePart(Part part,const char* data,unsigned n,const Display& d,Preferences& p,unsigned& refresh,bool& fallback,
                       unsigned* nextEnhanced=nullptr) {
    unsigned at=0,v=0,w=0,h=0,f=0,enhanced=0;fallback=false;
    if(!number(data,n,at,"Version=",v) || v!=1)return false;
    Preferences out=p;unsigned interval=refresh;
    switch(part){
    case DisplayPart:
        if(!number(data,n,at,"Width=",w)||!number(data,n,at,"Height=",h)||!number(data,n,at,"Format=",f))return false;
        if((w||h||f) && (w<320||w>16384||h<200||h>16384||(f!=PIXEL_XRGB8888 && f!=PIXEL_RGB332)))return false;
        out.videoMode=0;fallback=w||h||f;
        if(d.modes)for(unsigned i=0;i<d.count;++i)if(sameMode(d.modes[i],{w,h,f})){out.videoMode=i;fallback=false;break;}
        break;
    case MousePart:if(!number(data,n,at,"MouseSpeed=",v)||v<1||v>2)return false;out.pointerSpeed=v;break;
    case KeyboardPart:if(!literal(data,n,at,"Layout=US")||!newline(data,n,at))return false;break;
    case InfoPart:if(!literal(data,n,at,"MemoryUnit=MiB")||!newline(data,n,at))return false;break;
    case OtherPart:
        if(!number(data,n,at,"Accent=",v)||v>2 || !number(data,n,at,"StartGraphics=",f)||f>1)return false;
        // Older Version=1 disks can omit either or both optional lines.
        if(at<n && data[at]=='S' && (!number(data,n,at,"StartupTheme=",w) || w>1))return false;
        if(at<n && (!number(data,n,at,"EnhancedUI=",enhanced) || enhanced>1))return false;
        out.accent=v;out.startupGraphics=f;out.theme=out.startupTheme=w;break;
    case TasksPart:if(!number(data,n,at,"RefreshMs=",v)||v<250||v>5000||v%10)return false;interval=v;break;
    default:return false;
    }
    if(at!=n)return false;
    if(part==OtherPart && nextEnhanced)*nextEnhanced=enhanced;
    p=out;refresh=interval;return true;
}
inline unsigned encodePart(Part part,const Preferences& p,const Display& d,char (&out)[128],unsigned nextEnhanced=0) {
    char* at=out;auto put=[&](const char* s){while(*s)*at++=*s++;};
    auto num=[&](const char* name,unsigned v){put(name);char digits[10];unsigned n=0;do{digits[n++]=char('0'+v%10);v/=10;}while(v);while(n)*at++=digits[--n];*at++='\n';};
    put("Version=1\n");
    switch(part){
    case DisplayPart:{const auto m=d.modes && p.videoMode<d.count?d.modes[p.videoMode]:VideoMode{};num("Width=",m.width);num("Height=",m.height);num("Format=",m.format);break;}
    case MousePart:num("MouseSpeed=",p.pointerSpeed);break;
    case OtherPart:
        num("Accent=",p.accent);num("StartGraphics=",p.startupGraphics);
        num("StartupTheme=",p.startupTheme);num("EnhancedUI=",nextEnhanced);break;
    default:return 0;
    }
    return unsigned(at-out);
}
}
