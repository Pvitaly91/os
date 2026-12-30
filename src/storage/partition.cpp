#include "storage/partition.hpp"
#include <string.h>

namespace os::partition {
namespace {
uint16_t u16(const uint8_t* p){return uint16_t(p[0]|uint16_t(p[1])<<8);}
uint32_t u32(const uint8_t* p){return uint32_t(u16(p))|uint32_t(u16(p+2))<<16;}
Sector u64(const uint8_t* p){return Sector(u32(p))|(Sector(u32(p+4))<<32);}
bool zero(const uint8_t* p,unsigned n){while(n--)if(*p++)return false;return true;}
bool range(Sector first,Sector count,Sector limit){return count&&first<limit&&count<=limit-first;}
bool overlap(Sector a,Sector n,Sector b,Sector m){return a<b?b-a<n:a-b<m;}
bool read(BlockDevice& d,Sector l,uint8_t* b){return l<d.sectors&&d.read&&d.read(d.context,l,1,b)==0;}
bool signature(const uint8_t* b){return b[510]==0x55&&b[511]==0xaa;}
bool power2(unsigned n){return n&&!(n&(n-1));}
bool fatBoot(const uint8_t* b,Sector limit){
    if(signature(b)&&!memcmp(b,"\xeb\x76\x90""EXFAT   ",11))
        return b[108]==9&&u64(b+72)>=16&&u64(b+72)<=limit;
    if(b[0]!=0xeb&&b[0]!=0xe9&&b[0]!=0xe8)return false;
    const auto total=u16(b+19)?u16(b+19):u32(b+32);
    if(u16(b+11)!=512||!power2(b[13])||!u16(b+14)||(b[16]!=1&&b[16]!=2)||total<16||total>limit)return false;
    if(signature(b)&&!memcmp(b+82,"FAT32   ",8))return u32(b+36)!=0;
    return u16(b+17)!=0&&u16(b+22)!=0;
}
Kind mbrKind(uint8_t t){
    switch(t){case 0x05:case 0x0f:case 0x85:return Kind::Extended;
    case 0x01:case 0x04:case 0x06:case 0x07:case 0x0b:case 0x0c:case 0x0e:return Kind::Data;
    case 0xef:return Kind::Efi;default:return Kind::Other;}
}
bool add(Table& t,Entry e){
    if(t.count==MaxPartitions)return false;
    for(unsigned i=0;i<t.count;++i)if(overlap(e.first,e.count,t.entries[i].first,t.entries[i].count))return false;
    t.entries[t.count++]=e;return true;
}
uint32_t crc(uint32_t c,const uint8_t* p,unsigned n){
    while(n--){c^=*p++;for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);}
    return c;
}
constexpr uint8_t BasicData[]={0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7};
constexpr uint8_t Esp[]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b};
Result gpt(BlockDevice& d,Table& t,Sector lba){
    uint8_t b[512];
    if(!read(d,lba,b))return Result::Io;
    if(memcmp(b,"EFI PART",8)||u32(b+8)!=0x10000)return Result::Invalid;
    const auto size=u32(b+12),expected=u32(b+16);
    if(size<92||size>512||u32(b+20)||u64(b+24)!=lba||u64(b+32)!=(lba==1?d.sectors-1:1))return Result::Invalid;
    memset(b+16,0,4);if((crc(~0u,b,size)^~0u)!=expected)return Result::Invalid;
    const Sector lo=u64(b+40),hi=u64(b+48),start=u64(b+72);
    const uint32_t n=u32(b+80),stride=u32(b+84),arrayCrc=u32(b+88);
    if(lo<2||hi<lo||hi>=d.sectors-1||!n||stride<128||!power2(stride))return Result::Invalid;
    if(n>4096||stride>4096||Sector(n)*stride>2u*1024*1024)return Result::Unsupported;
    const uint32_t bytes=n*stride,sectors=(bytes+511)/512;
    if(!range(start,sectors,d.sectors)||start<2||
       (lba==1?start+sectors>lo:start<=hi||start+sectors>lba))return Result::Invalid;
    t.count=0;uint32_t c=~0u;
    for(uint32_t i=0;i<sectors;++i){
        if(!read(d,start+i,b))return Result::Io;
        const unsigned used=bytes-i*512<512?bytes-i*512:512;
        c=crc(c,b,used);
        for(unsigned at=0;at<used;at+=128){
            const uint32_t offset=i*512+at;
            if(offset%stride||zero(b+at,16))continue;
            const Sector first=u64(b+at+32),last=u64(b+at+40),attr=u64(b+at+48);
            if(zero(b+at+16,16)||first<lo||last<first||last>hi)return Result::Invalid;
            const auto kind=!memcmp(b+at,BasicData,16)?Kind::Data:!memcmp(b+at,Esp,16)?Kind::Efi:Kind::Other;
            if(t.count==MaxPartitions)return Result::Unsupported;
            for(unsigned j=0;j<t.count;++j)if(!memcmp(t.entries[j].guid,b+at+16,16))return Result::Invalid;
            Entry e{first,last-first+1,offset/stride+1,kind,0,(attr&(Sector(1)<<60))!=0,{}};
            memcpy(e.guid,b+at+16,16);
            if(!add(t,e))return Result::Invalid;
        }
    }
    return (c^~0u)==arrayCrc?Result::Ok:Result::Invalid;
}
Result mbr(BlockDevice& d,Table& t,const uint8_t* m){
    Entry primary[4]{};unsigned count=0;Sector ext=0,extSize=0;
    for(unsigned i=0;i<4;++i){
        const auto* p=m+446+i*16;
        if(zero(p,16))continue;
        const auto type=p[4];const Sector first=u32(p+8),size=u32(p+12);
        if((p[0]&&p[0]!=0x80)||!type||!first||!range(first,size,d.sectors))return Result::Invalid;
        Entry e{first,size,i+1,mbrKind(type),type,false};
        for(unsigned j=0;j<count;++j)if(overlap(first,size,primary[j].first,primary[j].count))return Result::Invalid;
        primary[count++]=e;
        if(e.kind==Kind::Extended){if(ext)return Result::Invalid;ext=first;extSize=size;}
        else if(!add(t,e))return Result::Invalid;
    }
    if(!count)return Result::NoTable;
    if(!ext)return Result::Ok;
    Sector seen[MaxPartitions];unsigned n=0;Sector at=ext;uint8_t b[512];
    for(;;){
        if(n==MaxPartitions)return Result::Unsupported;
        for(unsigned j=0;j<n;++j)if(seen[j]==at)return Result::Invalid;
        for(unsigned j=0;j<t.count;++j)if(overlap(at,1,t.entries[j].first,t.entries[j].count))return Result::Invalid;
        seen[n++]=at;
        if(!read(d,at,b))return Result::Io;
        if(!signature(b)||!zero(b+478,32))return Result::Invalid;
        const auto* p=b+446;const auto type=p[4];const Sector rel=u32(p+8),size=u32(p+12);
        if((p[0]&&p[0]!=0x80)||!type||type==0xee||mbrKind(type)==Kind::Extended||!rel||
           rel>=ext+extSize-at||!range(at+rel-ext,size,extSize))return Result::Invalid;
        const Sector first=at+rel;
        for(unsigned j=0;j<n;++j)if(overlap(first,size,seen[j],1))return Result::Invalid;
        if(t.count==MaxPartitions)return Result::Unsupported;
        if(!add(t,{first,size,n+4,mbrKind(type),type,false}))return Result::Invalid;
        p+=16;if(zero(p,16))break;
        const Sector next=u32(p+8),span=u32(p+12);
        if(p[0]||mbrKind(p[4])!=Kind::Extended||!next||!range(next,span,extSize))return Result::Invalid;
        at=ext+next;
    }
    return Result::Ok;
}
}
Result scan(BlockDevice& d,Table& t){
    t={};if(d.sector_size!=512||d.sectors<1)return Result::Unsupported;
    uint8_t b[512];if(!read(d,0,b))return Result::Io;
    bool protective=false;
    if(signature(b))for(unsigned i=0;i<4;++i)if(b[450+i*16]==0xee)protective=true;
    if(protective){
        if(d.sectors<6)return Result::Invalid;
        t.scheme=Scheme::Gpt;
        auto r=gpt(d,t,1);
        if(r!=Result::Ok){t.count=0;r=gpt(d,t,d.sectors-1);t.backup=r==Result::Ok;}
        if(r!=Result::Ok)t.count=0;
        return r;
    }
    if(fatBoot(b,d.sectors)){
        t.scheme=Scheme::Superfloppy;t.count=1;t.entries[0]={0,d.sectors,0,Kind::Data,0,false};return Result::Ok;
    }
    if(!signature(b))return Result::NoTable;
    t.scheme=Scheme::Mbr;auto r=mbr(d,t,b);if(r!=Result::Ok)t.count=0;return r;
}
bool fatVolume(BlockDevice& d,const Entry& e){
    uint8_t b[512];return e.kind==Kind::Data&&range(e.first,e.count,d.sectors)&&read(d,e.first,b)&&fatBoot(b,e.count);
}
const char* name(Scheme s){switch(s){case Scheme::Mbr:return "MBR";case Scheme::Gpt:return "GPT";case Scheme::Superfloppy:return "SFD";default:return "NONE";}}
}
