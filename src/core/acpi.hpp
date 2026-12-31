#pragma once
#include "core/power.hpp"
#include "core/apic_topology.hpp"

namespace os::acpi {
struct Reader { const uint8_t* (*map)(uint32_t,uint32_t); };
struct Register { uint32_t address=0; uint8_t space=0,bytes=0; explicit operator bool() const{return address&&bytes;} };
struct Config {
    power::Status status{};
    apic::Topology interrupts{};
    Register pm1a{},pm1b{},reset{},sleepControl{},sleepStatus{};
    uint32_t hpetAddress=0,smi=0;uint8_t enable=0,resetValue=0,s5a=0,s5b=0;
    bool hasS5=false,legacyReset=true;
};
inline uint32_t le(const uint8_t* p,unsigned n){uint32_t x=0;for(unsigned i=0;i<n;++i)x|=uint32_t(p[i])<<(8*i);return x;}
inline bool eq(const uint8_t* p,const char* s,unsigned n){for(unsigned i=0;i<n;++i)if(p[i]!=uint8_t(s[i]))return false;return true;}
inline bool sum(const uint8_t* p,uint32_t n){uint8_t s=0;while(n--)s=uint8_t(s+*p++);return s==0;}
inline const uint8_t* map(Reader r,uint32_t a,uint32_t n){return a&&n&&n-1<=0xffffffffu-a?r.map(a,n):nullptr;}
inline const uint8_t* table(Reader r,uint32_t a,const char* sig=nullptr){
    auto p=map(r,a,36);if(!p||(sig&&!eq(p,sig,4)))return nullptr;
    auto n=le(p+4,4);if(n<36||n>1024*1024)return nullptr;
    p=map(r,a,n);return p&&sum(p,n)?p:nullptr;
}
inline Register gas(const uint8_t* p){
    if(p[0]>1||p[2]||le(p+8,4))return {};
    unsigned n=p[1]/8;
    if((p[1]%8)||(n!=1&&n!=2&&n!=4)||(p[3]&&p[3]!=(n==1?1:n==2?2:3)))return {};
    uint32_t a=le(p+4,4);
    if(!a||a>0xffffffffu-(n-1)||(p[0]==1&&a+n-1>65535)||(p[0]==0&&a%n))return {};
    return {a,p[0],uint8_t(n)};
}
inline Register legacy(uint32_t a,unsigned n){return a&&a<=65535&&(n==2||n==4)&&a+n-1<=65535?Register{a,1,uint8_t(n==4?4:2)}:Register{};}
inline bool pkg(const uint8_t*& p,const uint8_t* end,const uint8_t*& limit){
    if(p>=end)return false;const auto* start=p;unsigned lead=*p++,extra=lead>>6;
    if(unsigned(end-p)<extra)return false;
    uint32_t n=lead&(extra?15:63);for(unsigned i=0;i<extra;++i)n|=uint32_t(*p++)<<(4+8*i);
    if(n<unsigned(p-start)||n>uint32_t(end-start))return false;limit=start+n;return true;
}
inline bool integer(const uint8_t*& p,const uint8_t* end,uint32_t& v){
    if(p>=end)return false;unsigned op=*p++,n=0;
    if(op==0||op==1||op==255){v=op==255?power::Unknown:op;return true;}
    if(op==0x0a)n=1;else if(op==0x0b)n=2;else if(op==0x0c)n=4;else if(op==0x0e)n=8;else return false;
    if(unsigned(end-p)<n||(n==8&&le(p+4,4)))return false;v=le(p,n>4?4:n);p+=n;return true;
}
inline bool name(const uint8_t*& p,const uint8_t* end,const char* s){
    if(p<end&&*p==0x5c)++p;
    if(end-p<4||!eq(p,s,4))return false;p+=4;return true;
}
inline bool package(const uint8_t* p,const uint8_t* end,uint32_t* out,unsigned count){
    if(p>=end||*p++!=0x12)return false;const uint8_t* lim;
    if(!pkg(p,end,lim)||p>=lim||*p++<count)return false;
    for(unsigned i=0;i<count;++i)if(!integer(p,lim,out[i]))return false;
    return true;
}
inline const uint8_t* bufferEnd(const uint8_t* p,const uint8_t* end){
    if(p>=end||*p!=0x11)return nullptr;
    auto q=p+1;const uint8_t* bound;uint32_t size;
    if(!pkg(q,end,bound)||!integer(q,bound,size)||size<uint32_t(bound-q))return nullptr;
    return bound;
}
inline const uint8_t* object(const uint8_t* p,const uint8_t* end,const char* target,const uint8_t*& lim){
    for(;p<end;++p){
        if(*p==0x08){auto q=p+1;if(name(q,end,target)){lim=end;return q;}}
        if(*p==0x14){auto q=p+1;const uint8_t* bound;
            if(pkg(q,end,bound)&&name(q,bound,target)&&q<bound&&(*q++&7)==0&&q<bound&&*q++==0xa4){lim=bound;return q;}
        }
        if(const auto* skip=bufferEnd(p,end))p=skip-1;
    }return nullptr;
}
inline bool values(const uint8_t* p,const uint8_t* end,const char* target,uint32_t* v,unsigned n){
    const uint8_t* lim=nullptr;auto q=object(p,end,target,lim);return q&&package(q,lim,v,n);
}
inline bool value(const uint8_t* p,const uint8_t* end,const char* target,uint32_t& v){
    const uint8_t* lim=nullptr;auto q=object(p,end,target,lim);return q&&integer(q,lim,v);
}
inline bool hid(const uint8_t* p,const uint8_t* end,const char* id,uint32_t compressed){
    const uint8_t* lim=nullptr;auto q=object(p,end,"_HID",lim);if(!q||q>=lim)return false;
    if(*q==0x0d)return lim-q>=9&&eq(q+1,id,7)&&q[8]==0;
    uint32_t v;return compressed&&integer(q,lim,v)&&v==compressed;
}
// Deliberately static AML subset: never execute AML or touch an EC.
// Sleep definitions must be literal, unique, and in a bounded package.
inline void aml(Config& c,const uint8_t* p,const uint8_t* end){
    for(;p<end;++p){
        if(const auto* skip=bufferEnd(p,end)){p=skip-1;continue;}
        if(*p==0x08){
            for(unsigned s=1;s<=5;++s){
                char key[]="_S0_";key[2]=char('0'+s);auto q=p+1;uint32_t v[2];
                if(!name(q,end,key)||!package(q,end,v,2)||v[0]>7||v[1]>7)continue;
                if(s==5){
                    if(c.hasS5&&(c.s5a!=v[0]||c.s5b!=v[1])){c.status.sleepMask&=~(1u<<5);c.hasS5=false; c.s5a=255;}
                    else if(c.s5a!=255){c.s5a=uint8_t(v[0]);c.s5b=uint8_t(v[1]);c.hasS5=true;c.status.sleepMask|=1u<<5;}
                }else c.status.sleepMask|=1u<<s;
            }
        }
        if(end-p<3||p[0]!=0x5b||p[1]!=0x82)continue;
        auto q=p+2;const uint8_t* bound;if(!pkg(q,end,bound)||bound-q<4)continue;
        if(hid(q+4,bound,"PNP0C0A",0x0a0cd041u)){
            if(c.status.batteries++==0){
                uint32_t v[5];auto& st=c.status;
                if(values(q+4,bound,"_BIX",v,5)){st.unit=v[1];st.design=v[2];st.lastFull=v[3];}
                else if(values(q+4,bound,"_BIF",v,4)){st.unit=v[0];st.design=v[1];st.lastFull=v[2];}
                if(values(q+4,bound,"_BST",v,4)){st.batteryState=v[0];st.rate=v[1];st.remaining=v[2];st.voltage=v[3];}
            }
        }
        if(hid(q+4,bound,"ACPI0003",0)){uint32_t v;if(value(q+4,bound,"_PSR",v)&&v<=1)c.status.acOnline=v;}
    }
}
inline uint32_t rsdp(Reader r,uint32_t start,uint32_t bytes){
    for(uint32_t i=0;i+20<=bytes;i+=16){
        auto p=map(r,start+i,20);if(!p||!eq(p,"RSD PTR ",8)||!sum(p,20))continue;
        if(p[15]>=2){p=map(r,start+i,36);if(!p)continue;auto n=le(p+20,4);if(n<36||n>4096)continue;p=map(r,start+i,n);if(!p||!sum(p,n))continue;}
        return start+i;
    }return 0;
}
inline Config discover(Reader r,uint32_t ebda,uint32_t suppliedRsdp=0){
    Config c;
    uint32_t a=suppliedRsdp?rsdp(r,suppliedRsdp,20):0;
    if(!a)a=ebda>=0x80000&&ebda<=0x9fc00?rsdp(r,ebda,1024):0;
    if(!a)a=rsdp(r,0xe0000,0x20000);
    if(!a)return c;
    auto p=map(r,a,20);c.status.flags|=power::Firmware;c.status.revision=p[15];
    const uint8_t* root=nullptr;unsigned stride=4;
    if(p[15]>=2){p=map(r,a,36);if(!le(p+28,4)){root=table(r,le(p+24,4),"XSDT");if(root)stride=8;}}
    if(!root)root=table(r,le(p+16,4),"RSDT");
    if(!root||(le(root+4,4)-36)%stride)return c;
    c.status.flags|=power::RootTable;
    const uint8_t* f=nullptr;const uint32_t n=le(root+4,4);bool hpetConflict=false,madtSeen=false,madtConflict=false;
    for(uint32_t i=36;i<n;i+=stride){
        if(stride==8&&le(root+i+4,4))continue;
        auto t=table(r,le(root+i,4),"FACP");if(t){if(f&&f!=t)return c;f=t;}
        auto madt=table(r,le(root+i,4),"APIC");
        if(madt){if(madtSeen)madtConflict=true;else{madtSeen=true;apic::parse(madt,le(madt+4,4),c.interrupts);}}
        auto h=table(r,le(root+i,4),"HPET");
        if(h&&le(h+4,4)>=56&&h[40]==0&&(h[41]==0||h[41]==64)&&h[42]==0&&!le(h+48,4)){
            const auto address=le(h+44,4);
            if(address>=0x100000u&&!(address&4095u)){
                if(c.hpetAddress&&c.hpetAddress!=address)hpetConflict=true;
                c.hpetAddress=address;
            }
        }
    }
    if(hpetConflict)c.hpetAddress=0;
    if(madtConflict)c.interrupts={};
    if(!f||le(f+4,4)<116)return c;
    const uint32_t fl=le(f+112,4),len=le(f+4,4);
    c.status.flags|=power::FixedTable;
    if(f[8]>=2)c.legacyReset=(le(f+109,2)&2)!=0;
    if(fl&(1u<<20)){c.status.flags|=power::ReducedHardware;if(len>=268){c.sleepControl=gas(f+244);c.sleepStatus=gas(f+256);}}
    else {
        c.pm1a=legacy(le(f+64,4),f[89]);c.pm1b=legacy(le(f+68,4),f[89]);
        if(len>=196){auto x=gas(f+172),y=gas(f+184);if(x&&x.bytes>=2)c.pm1a=x;if(y&&y.bytes>=2)c.pm1b=y;}
        c.smi=le(f+48,4);c.enable=f[52];if(c.smi>65535)c.smi=0;
    }
    if(len>=129&&(fl&(1u<<10))){c.reset=gas(f+116);c.resetValue=f[128];if(c.reset.bytes!=1)c.reset={};}
    const uint8_t* dsdt=nullptr;
    if(len>=148&&!le(f+144,4))dsdt=table(r,le(f+140,4),"DSDT");
    if(!dsdt)dsdt=table(r,le(f+40,4),"DSDT");
    if(dsdt){c.status.flags|=power::StaticAml;aml(c,dsdt+36,dsdt+le(dsdt+4,4));}
    for(uint32_t i=36;i<n;i+=stride){if(stride==8&&le(root+i+4,4))continue;auto t=table(r,le(root+i,4),"SSDT");if(t)aml(c,t+36,t+le(t+4,4));}
    if(c.hasS5&&((c.status.flags&power::ReducedHardware)?c.sleepControl.bytes==1:bool(c.pm1a)))c.status.flags|=power::Shutdown;
    if(c.reset)c.status.flags|=power::Reset;
    if(c.legacyReset)c.status.flags|=power::LegacyReset;
    return c;
}
inline uint32_t sleepValue(uint32_t old,uint32_t type,bool enable){return (old&~0x3c00u)|(type<<10)|(enable?0x2000u:0);}
}
