#pragma once
#include "core/app_metadata.hpp"
#include "fs/files.hpp"
#include <string.h>

namespace os::properties {
inline char* number(char* p,uint64_t n){char rev[20];unsigned i=0;do{auto q=n/10;rev[i++]=char('0'+unsigned(n-q*10));n=q;}while(n);while(i)*p++=rev[--i];*p=0;return p;}
inline char* add(char* p,const char* s){while(*s)*p++=*s++;*p=0;return p;}
inline char* two(char* p,unsigned n){*p++=char('0'+n/10);*p++=char('0'+n%10);*p=0;return p;}
inline void date(uint32_t value,bool time,char (&out)[32]){
    const unsigned d=value>>16,t=value&0xffff,month=(d>>5)&15,day=d&31;
    const unsigned h=t>>11,m=(t>>5)&63,s=(t&31)*2;
    if(!d || !month || month>12 || !day || (time && (h>23 || m>59 || s>59))){add(out,"Not recorded");return;}
    auto* p=number(out,1980+(d>>9));*p++='-';p=two(p,month);*p++='-';p=two(p,day);
    if(time){*p++=' ';p=two(p,h);*p++=':';p=two(p,m);*p++=':';two(p,s);}
}
inline void size(uint64_t bytes,char (&out)[64]){
    auto* p=number(out,bytes);p=add(p," bytes");
    if(bytes>=1048576){p=add(p,"  (");p=number(p,bytes>>20);*p++='.';p=two(p,unsigned((bytes&0xfffff)*100/1048576));add(p," MiB)");}
}
struct ModuleHeader {uint32_t bytes,abi,machine,id,role,base,entry,writable,fixups;};
// Inspect the header only; this does not certify checksum, relocations or launchability.
inline bool moduleHeader(const uint8_t* p,size_t n,uint64_t fileSize,ModuleHeader& out){
    if(!p || n<44 || module::metadataWord(p,0)!=0x314d534fu)return false;
    ModuleHeader m{module::metadataWord(p,4),module::metadataWord(p,16),module::metadataWord(p,20),module::metadataWord(p,24),module::metadataWord(p,28),module::metadataWord(p,32),module::metadataWord(p,8),module::metadataWord(p,36),module::metadataWord(p,40)};
    if(m.bytes!=fileSize || m.bytes<=4096 || (m.bytes&4095) || m.role<1 || m.role>4 || m.entry<m.base || m.entry-m.base<4096 || m.entry-m.base>=m.writable || m.writable<8192 || m.writable>m.bytes || (m.writable&4095) || m.fixups>(4096-44)/4)return false;
    out=m;return true;
}
inline constexpr char LinkHeader[]="OSLINK1\n";
constexpr unsigned LinkCapacity=PathCapacity+sizeof LinkHeader;
inline bool linkTarget(const char* bytes,size_t n,Path& target){
    constexpr unsigned h=sizeof LinkHeader-1;
    if(!bytes || n<=h+1 || n>=LinkCapacity || memcmp(bytes,LinkHeader,h) || bytes[n-1]!='\n')return false;
    char path[PathCapacity]{};if(n-h-1>=sizeof path)return false;
    for(unsigned i=h;i<n-1;++i){if(!bytes[i] || bytes[i]=='\r' || bytes[i]=='\n')return false;path[i-h]=bytes[i];}
    return Path::parse(path,target)==Error::ok && !strcmp(path+1,target.text()+1);
}
inline unsigned linkBytes(const Path& target,char (&out)[LinkCapacity]){
    const unsigned h=sizeof LinkHeader-1,n=unsigned(strlen(target.text()));
    if(!target.drive() || n+h+1>=sizeof out)return 0;
    memcpy(out,LinkHeader,h);memcpy(out+h,target.text(),n);out[h+n]='\n';return h+n+1;
}
}
