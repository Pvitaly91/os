#pragma once
#include "core/program.hpp"

namespace os::app::config {
constexpr const char* PathName="C:\\OS\\Configs\\settings.cfg";
constexpr const char* Directory="C:\\OS\\Configs";
constexpr const char* LegacyPath="C:\\OS\\SETTINGS.CFG";
constexpr unsigned Capacity=4096;
constexpr unsigned CatalogCapacity=3072;
inline constexpr char DefaultCatalog[]=
    "\n"
    "[Section.Display]\n"
    "Name=Display\n"
    "Program=C:\\OS\\Apps\\Settings\\dispcfg.app\n"
    "Enabled=1\n"
    "Order=10\n"
    "\n"
    "[Section.Mouse]\n"
    "Name=Mouse\n"
    "Program=C:\\OS\\Apps\\Settings\\mouse.app\n"
    "Enabled=1\n"
    "Order=20\n"
    "\n"
    "[Section.Keyboard]\n"
    "Name=Keyboard\n"
    "Program=C:\\OS\\Apps\\Settings\\keyboard.app\n"
    "Enabled=1\n"
    "Order=30\n"
    "\n"
    "[Section.SystemInfo]\n"
    "Name=System info\n"
    "Program=C:\\OS\\Apps\\Settings\\sysinfo.app\n"
    "Enabled=1\n"
    "Order=40\n"
    "\n"
    "[Section.Other]\n"
    "Name=Other\n"
    "Program=C:\\OS\\Apps\\Settings\\other.app\n"
    "Enabled=1\n"
    "Order=50\n"
    "\n"
    "[Section.Tasks]\n"
    "Name=Tasks\n"
    "Program=C:\\OS\\Apps\\Settings\\taskmgr.app\n"
    "Enabled=1\n"
    "Order=60\n"
    "\n[Section.Associations]\n"
    "Name=File types\n"
    "Program=C:\\OS\\Apps\\Settings\\assoc.app\n"
    "Enabled=1\n"
    "Order=70\n"
    "\n[Section.Devices]\n"
    "Name=Devices\n"
    "Program=C:\\OS\\Apps\\Settings\\devices.app\n"
    "Enabled=1\n"
    "Order=80\n"
    "\n[Section.Power]\n"
    "Name=Power\n"
    "Program=C:\\OS\\Apps\\Settings\\power.app\n"
    "Enabled=1\n"
    "Order=90\n";
inline Preferences defaults(){return {0,1,0,0};}
inline bool same(const Preferences& a,const Preferences& b) {
    return a.accent==b.accent && a.pointerSpeed==b.pointerSpeed &&
        a.videoMode==b.videoMode && a.startupGraphics==b.startupGraphics && a.startupTheme==b.startupTheme;
}
inline bool sameMode(const VideoMode& a,const VideoMode& b) {
    return a.width==b.width && a.height==b.height && a.format==b.format;
}
inline const char* key(unsigned i) {
    constexpr const char* names[]={"Version=","Accent=","MouseSpeed=","StartGraphics=","Width=","Height=","Format=","StartupTheme=","EnhancedUI="};
    return names[i];
}
inline unsigned encode(const Preferences& p,const Display& d,char (&out)[Capacity],unsigned nextEnhanced=0) {
    const VideoMode mode=d.modes && p.videoMode<d.count?d.modes[p.videoMode]:VideoMode{};
    const unsigned v[]={1,p.accent,p.pointerSpeed,p.startupGraphics,mode.width,mode.height,mode.format,p.startupTheme,nextEnhanced};
    char* at=out;
    for(unsigned i=0;i<(nextEnhanced?9u:p.startupTheme?8u:7u);++i) {
        for(const char* k=key(i);*k;++k)*at++=*k;
        char digits[10];unsigned n=v[i],count=0;
        do{digits[count++]=char('0'+n%10);n/=10;}while(n);
        while(count)*at++=digits[--count];
        *at++='\n';
    }
    return unsigned(at-out);
}
// Fixed, versioned format; invalid/truncated files cannot partially change preferences.
inline bool decode(const char* data,unsigned length,const Display& d,Preferences& out,bool& modeFallback,
                   unsigned* catalogOffset=nullptr,unsigned* nextEnhanced=nullptr) {
    if(!length || length>=Capacity)return false;
    unsigned v[9]{},pos=0;
    for(unsigned i=0;i<9;++i) {
        if(i>=7 && (pos==length || data[pos]!=key(i)[0]))continue;
        for(const char* k=key(i);*k;++k)if(pos==length || data[pos++]!=*k)return false;
        if(pos==length || data[pos]<'0' || data[pos]>'9')return false;
        do {
            if(v[i]>1000000u)return false;
            v[i]=v[i]*10+unsigned(data[pos++]-'0');
        }while(pos<length && data[pos]>='0' && data[pos]<='9');
        if(pos<length && data[pos]=='\r')++pos;
        if(pos==length || data[pos++]!='\n')return false;
    }
    if((!catalogOffset && pos!=length) || length-pos>=CatalogCapacity || v[0]!=1 || v[1]>2 || v[2]<1 || v[2]>2 || v[3]>1)return false;
    const bool noMode=!v[4] && !v[5] && !v[6];
    if(!noMode && (v[4]<320 || v[4]>16384 || v[5]<200 || v[5]>16384 ||
        (v[6]!=PIXEL_XRGB8888 && v[6]!=PIXEL_RGB332)))return false;
    if(v[7]>1 || v[8]>1)return false;
    Preferences p{v[1],v[2],0,v[3],v[7],v[7]};modeFallback=!noMode;
    if(d.modes)for(unsigned i=0;i<d.count;++i)if(sameMode(d.modes[i],{v[4],v[5],v[6]})) {
        p.videoMode=i;modeFallback=false;break;
    }
    if(catalogOffset){for(unsigned i=pos;i<length;++i)if(!data[i])return false;*catalogOffset=pos;}
    if(nextEnhanced)*nextEnhanced=v[8];
    out=p;return true;
}
}
