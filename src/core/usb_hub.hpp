#pragma once
#include <stdint.h>
namespace os::usb {
inline uint32_t wire16(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8);}
struct Identity {uint32_t vid,pid,cls,sub,protocol,configuration;};
inline bool identity(const uint8_t* b,uint32_t n,Identity& d){
    if(n!=18||b[0]!=18||b[1]!=1||!b[17])return false;
    d={wire16(b+8),wire16(b+10),b[4],b[5],b[6],0};return true;
}
inline bool configuration(const uint8_t* b,uint32_t n,Identity& d){
    if(n<9||b[0]<9||b[1]!=2||wire16(b+2)!=n||!b[5])return false;
    bool first=false;for(uint32_t p=0;p<n;){
        if(n-p<2||b[p]<2||b[p]>n-p)return false;
        if(b[p+1]==4){if(b[p]<9)return false;
            if(!first&&b[p+3]==0){first=true;if(!d.cls){d.cls=b[p+5];d.sub=b[p+6];d.protocol=b[p+7];}}
        }
        p+=b[p];
    }
    d.configuration=b[5];return first;
}
struct HubDescriptor {uint32_t ports,characteristics,powerDelay;};
inline bool hubDescriptor(const uint8_t* b,uint32_t n,bool super,HubDescriptor& d){
    if(n<(super?12u:7u)||b[1]!=(super?0x2a:0x29)||!b[2]||b[0]>n)return false;
    const uint32_t required=super?12u:7u+((uint32_t(b[2])+8)/8)+((uint32_t(b[2])+7)/8);
    if(b[0]<required)return false;d={b[2],wire16(b+3),uint32_t(b[5])*2};return true;
}
struct HubPort {uint32_t status,change,speed;};
inline HubPort decodePort(const uint8_t* b,bool super){
    const auto s=wire16(b),c=wire16(b+2);
    return {s,c,(s&1)?(super?8u:((s&(1u<<10))?4u:(s&(1u<<9))?1u:2u)):0};
}
}
