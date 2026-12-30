#pragma once
#include "core/usb_host.h"
#include <stdint.h>

namespace os::usb::msc {
struct Interface {uint32_t number;UsbEndpointConfig in,out;};
inline bool interface(const uint8_t* b,uint32_t n,uint32_t speed,Interface& out){
    Interface candidate{};bool active=false;
    for(uint32_t p=0;p<n;){
        if(n-p<2||b[p]<2||b[p]>n-p)return false;
        const unsigned len=b[p],type=b[p+1];
        if(type==4){
            if(active&&candidate.in.number&&candidate.out.number){out=candidate;return true;}
            if(len<9)return false;
            candidate={};candidate.number=b[p+2];
            active=b[p+3]==0&&b[p+5]==8&&b[p+6]==6&&b[p+7]==0x50;
        }else if(active&&type==5){
            if(len<7)return false;
            const unsigned addr=b[p+2],packet=unsigned(b[p+4])|(unsigned(b[p+5])<<8);
            if((b[p+3]&3)==USB_BULK&&(addr&15)&&!(addr&0x70)){
                if(speed==USB_LOW|| (speed==USB_FULL?(packet!=8&&packet!=16&&packet!=32&&packet!=64):packet!=(speed>=USB_SUPER?1024u:512u)))return false;
                UsbEndpointConfig e{addr&15,(addr&128)?USB_IN:USB_OUT,USB_BULK,packet,0,0,0};
                if(speed>=USB_SUPER&&n-p-len>=6&&b[p+len]==6&&b[p+len+1]==48)e.maxBurst=b[p+len+2];
                if(e.maxBurst>15)return false;
                auto& dest=(addr&128)?candidate.in:candidate.out;
                if(dest.number)return false;dest=e;
            }
        }
        p+=len;
    }
    if(active&&candidate.in.number&&candidate.out.number){out=candidate;return true;}return false;
}
inline uint32_t le32(const uint8_t* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
inline uint32_t be32(const uint8_t* p){return uint32_t(p[3])|uint32_t(p[2])<<8|uint32_t(p[1])<<16|uint32_t(p[0])<<24;}
inline void putLE(uint8_t* p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=uint8_t(v>>(8*i));}
inline void putBE(uint8_t* p,uint64_t v,unsigned n){const uint32_t lo=uint32_t(v),hi=uint32_t(v>>32);for(unsigned i=0;i<n;++i)p[n-1-i]=i<4?uint8_t(lo>>(8*i)):uint8_t(hi>>(8*(i-4)));}
inline bool cbw(uint8_t* p,uint32_t tag,uint32_t bytes,bool in,unsigned lun,const uint8_t* cdb,unsigned len){
    if(!len||len>16||lun>15)return false;
    for(unsigned i=0;i<31;++i)p[i]=0;
    putLE(p,0x43425355);putLE(p+4,tag);putLE(p+8,bytes);p[12]=in?128:0;p[13]=uint8_t(lun);p[14]=uint8_t(len);
    for(unsigned i=0;i<len;++i)p[15+i]=cdb[i];return true;
}
inline bool csw(const uint8_t* p,uint32_t n,uint32_t tag,uint32_t expected,uint32_t& residue,uint8_t& status){
    if(n!=13||le32(p)!=0x53425355||le32(p+4)!=tag)return false;
    residue=le32(p+8);status=p[12];return residue<=expected&&status<=2;
}
inline bool capacity(const uint8_t* p,bool longCdb,uint64_t& sectors,uint32_t& size){
    const uint64_t last=longCdb?(uint64_t(be32(p))<<32)|be32(p+4):be32(p);
    if(last==UINT64_MAX||(!longCdb&&last==UINT32_MAX))return false;
    sectors=last+1;size=be32(p+(longCdb?8:4));return size!=0;
}
inline unsigned rw(uint8_t* p,bool write,uint64_t lba,uint32_t count){
    for(unsigned i=0;i<16;++i)p[i]=0;
    if(!count)return 0;
    if(lba<=UINT32_MAX&&count<=65535&&count-1<=UINT32_MAX-lba){
        p[0]=write?0x2a:0x28;putBE(p+2,lba,4);putBE(p+7,count,2);return 10;
    }
    p[0]=write?0x8a:0x88;putBE(p+2,lba,8);putBE(p+10,count,4);return 16;
}
}
