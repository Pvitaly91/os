#pragma once
#include "core/devices.h"
#include "core/usb_hub.hpp"
namespace os::usb::hid {
struct Interface {uint32_t number,protocol,endpoint,packet,interval,reportLength;};
// Scan all alternate-zero Boot HID interfaces, not just device class/first interface.
inline bool nextInterface(const uint8_t* b,uint32_t n,uint32_t& pos,Interface& out){
    Interface candidate{};bool boot=false;
    while(pos<n){if(n-pos<2||b[pos]<2||b[pos]>n-pos){pos=n;return false;}
        const auto* d=b+pos;const unsigned len=d[0];pos+=len;
        if(d[1]==4){if(len<9){pos=n;return false;}boot=d[3]==0&&d[5]==3&&(d[6]==0||(d[6]==1&&(d[7]==1||d[7]==2)));candidate={d[2],d[6]==1?d[7]:0u,0,0,0,0};}
        if(boot&&d[1]==0x21&&len>=6){for(unsigned i=0;i<d[5]&&6+3*i+3<=len;++i)if(d[6+3*i]==0x22)candidate.reportLength=wire16(d+7+3*i);}
        if(boot&&d[1]==5&&len>=7&&(d[2]&0x80)&&(d[2]&15)&&(d[3]&3)==3){
            const unsigned packet=wire16(d+4);if(packet<(candidate.protocol==1?8u:3u)||packet>64||!d[6])continue;
            candidate.endpoint=d[2]&15;candidate.packet=packet;candidate.interval=d[6];out=candidate;return true;}
    }return false;
}
// Bounded HID short-item parser for relative mouse reports. It does not assume
// that the fourth byte is a wheel, or that X/Y have eight-bit widths.
struct Field {unsigned bit=0,size=0;bool sign=false;};
struct MouseLayout {Field button[3],x,y,wheel;unsigned bytes=0,id=0;};
inline int32_t signedItem(uint32_t v,unsigned n){if(n&&n<4&&(v&(1u<<(8*n-1))))v|=~((1u<<(8*n))-1);return int32_t(v);}
inline bool mouseLayout(const uint8_t* b,unsigned n,MouseLayout& out){
    struct Global{uint32_t page=0,size=0,count=0,id=0;int32_t minimum=0;};
    Global g{},stack[4]{};unsigned sp=0,depth=0,mouseDepth=0;uint32_t offsets[256]{};
    uint32_t usage[32]{},num=0,min=0,max=0;bool range=false;MouseLayout r{};bool chosen=false;
    for(unsigned p=0;p<n;){unsigned tag=b[p++];if(tag==0xfe)return false;unsigned len=tag&3;if(len==3)len=4;if(len>n-p)return false;
        uint32_t v=0;for(unsigned i=0;i<len;++i)v|=uint32_t(b[p++])<<(8*i);unsigned type=(tag>>2)&3,item=tag>>4;
        if(type==1){switch(item){case 0:g.page=v;break;case 1:g.minimum=signedItem(v,len);break;case 7:g.size=v;break;case 8:if(!v||v>255)return false;g.id=v;break;case 9:g.count=v;break;case 10:if(sp==4)return false;stack[sp++]=g;break;case 11:if(!sp)return false;g=stack[--sp];break;default:break;}continue;}
        if(type==2){const uint32_t u=len==4?v:(g.page<<16)|v;if(item==0){if(num==32)return false;usage[num++]=u;}else if(item==1){min=u;range=true;}else if(item==2)max=u;continue;}
        if(type!=0)continue;
        if(item==10){if(++depth>32)return false;if(v==1&&num&&usage[0]==0x10002u&&!mouseDepth)mouseDepth=depth;}
        else if(item==12){if(!depth)return false;if(mouseDepth==depth)mouseDepth=0;--depth;}
        else if(item==8){if(!g.size||!g.count||g.size>32||g.count>512||g.size*g.count>512-offsets[g.id])return false;
            if(mouseDepth&&(v&3)==2&&g.size<=16){for(unsigned i=0;i<g.count;++i){uint32_t u=i<num?usage[i]:range&&min<=max&&i<=max-min?min+i:0;
                Field* f=nullptr;if((u>>16)==9&&(u&65535)>=1&&(u&65535)<=3)f=&r.button[(u&65535)-1];
                if((v&4)&&u==0x10030u)f=&r.x;if((v&4)&&u==0x10031u)f=&r.y;if((v&4)&&u==0x10038u)f=&r.wheel;
                if(f){if(!chosen){r.id=g.id;chosen=true;}if(g.id!=r.id||f->size)return false;*f={offsets[g.id]+i*g.size,g.size,g.minimum<0};}
            }}offsets[g.id]+=g.size*g.count;
        }
        num=0;range=false;min=max=0;
    }
    if(depth||sp||!r.x.size||!r.y.size||!chosen)return false;r.bytes=(offsets[r.id]+7)/8+(r.id?1:0);if(!r.bytes||r.bytes>64)return false;out=r;return true;
}
inline int extract(const uint8_t* b,Field f){uint32_t v=0;for(unsigned i=0;i<f.size;++i)v|=uint32_t((b[(f.bit+i)/8]>>((f.bit+i)%8))&1)<<i;
    if(f.sign&&f.size&&(v&(1u<<(f.size-1))))v|=~((1u<<f.size)-1);return int32_t(v);}
inline bool mouseReport(const MouseLayout& m,const uint8_t* b,unsigned n,unsigned& buttons,int& x,int& y,int& wheel){
    if(n!=m.bytes||(m.id&&b[0]!=m.id))return false;if(m.id)++b;buttons=0;for(unsigned i=0;i<3;++i)if(extract(b,m.button[i]))buttons|=1u<<i;
    x=extract(b,m.x);y=extract(b,m.y);wheel=extract(b,m.wheel);return true;
}inline unsigned modifiers(uint8_t m){return ((m&0x11)?PointerCtrl:0)|((m&0x22)?PointerShift:0);}
inline int key(unsigned u,unsigned mods,bool caps){
    const bool ctrl=(mods&PointerCtrl)!=0,shift=(mods&PointerShift)!=0;
    if(ctrl){switch(u){case 6:return K_COPY;case 27:return K_CUT;case 25:return K_PASTE;case 4:return K_SELECT_ALL;case 29:return K_UNDO;case 28:return K_REDO;default:return 0;}}
    if(u>=4&&u<=29)return int((shift!=caps?'A':'a')+u-4);
    if(u>=30&&u<=39)return (shift?"!@#$%^&*()":"1234567890")[u-30];
    if(u>=58&&u<=69){const int f[]={K_F1,K_F2,K_F3,K_F4,K_F5,K_F6,K_F7,K_F8,K_F9,K_F10,K_F11,K_F12};return f[u-58];}
    switch(u){case 40:case 88:return K_ENTER;case 41:return K_ESC;case 42:return K_BACK;case 43:return K_TAB;case 44:return ' ';
    case 45:return shift?'_':'-';case 46:return shift?'+':'=';case 47:return shift?'{':'[';case 48:return shift?'}':']';case 49:case 100:return shift?'|':'\\';
    case 51:return shift?':':';';case 52:return shift?'"':'\'';case 53:return shift?'~':'`';case 54:return shift?'<':',';case 55:return shift?'>':'.';case 56:return shift?'?':'/';
    case 73:return K_INSERT;case 74:return shift?K_SELECT_HOME:K_HOME;case 75:return K_PAGEUP;case 76:return shift?K_DELETE_PERMANENT:K_DELETE;
    case 77:return shift?K_SELECT_END:K_END;case 78:return K_PAGEDOWN;case 79:return shift?K_SELECT_RIGHT:K_RIGHT;case 80:return shift?K_SELECT_LEFT:K_LEFT;
    case 81:return shift?K_SELECT_DOWN:K_DOWN;case 82:return shift?K_SELECT_UP:K_UP;
    case 84:return '/';case 85:return '*';case 86:return '-';case 87:return '+';case 89:case 90:case 91:case 92:case 93:case 94:case 95:case 96:case 97:return '1'+u-89;case 98:return '0';case 99:return '.';default:return 0;}
}
struct State {uint8_t held[6]{};unsigned flags=0,repeat=0;uint32_t due=0;};
struct Event {int key;Pointer pointer;};
// Producer and consumer run on the serialized kernel scheduler/syscall path.
// IRQ-side readiness is read-only. On overflow discard stale events and enqueue
// an authoritative button snapshot so pointer capture cannot remain stuck.
class Input {
    Event events[128]{};unsigned head=0,count=0,counts[5]{},mice=0;bool caps=false;
    static constexpr unsigned mask(unsigned i){return i<3?1u<<i:i==3?PointerCtrl:PointerShift;}
    void update(State& s,unsigned f){for(unsigned i=0;i<5;++i){const auto m=mask(i);if((s.flags&m)&&!(f&m))--counts[i];if(!(s.flags&m)&&(f&m))++counts[i];}s.flags=f;}
    void push(int k,int x=0,int y=0){
        if(count==128){++dropped;head=count=0;events[count++]={K_POINTER,{0,0,flags()}};}
        events[(head+count)%128]={k,{x,y,flags()}};++count;
    }
    static bool has(const uint8_t* b,unsigned k){for(unsigned i=0;i<6;++i)if(b[i]==k)return true;return false;}
    static bool repeatable(int k){return (k>=32&&k<127)||k==K_BACK||k==K_DELETE||k==K_UP||k==K_DOWN||k==K_LEFT||k==K_RIGHT||k==K_SELECT_UP||k==K_SELECT_DOWN||k==K_SELECT_LEFT||k==K_SELECT_RIGHT;}
public:
    uint32_t dropped=0;
    unsigned flags()const{unsigned r=0;for(unsigned i=0;i<5;++i)if(counts[i])r|=mask(i);return r;}
    bool ready()const{return count!=0;}
    bool mouse()const{return mice!=0;}
    void attach(unsigned protocol){if(protocol==2)++mice;}
    void detach(State& s,unsigned protocol){const unsigned old=flags();update(s,0);s={};if(protocol==2&&mice)--mice;if((old^flags())&PointerButtons)push(K_POINTER);}
    int poll(Pointer* p){if(!count)return 0;const Event e=events[head];head=(head+1)%128;--count;if(p)*p=e.pointer;return e.key;}
    bool keyboard(State& s,const uint8_t* b,unsigned n,uint32_t now){
        if(n!=8||b[1])return false;for(unsigned i=2;i<8;++i)if(b[i]&&b[i]<4)return false; // rollover report: preserve old keys
        update(s,modifiers(b[0]));
        for(unsigned i=2;i<8;++i){unsigned u=b[i];if(!u||has(s.held,u))continue;bool duplicate=false;for(unsigned j=2;j<i;++j)if(b[j]==u)duplicate=true;if(duplicate)continue;
            if(u==57){caps=!caps;continue;}int k=key(u,flags(),caps);if(k)push(k);if(repeatable(k)){s.repeat=u;s.due=now+50;}}
        for(unsigned i=0;i<6;++i)s.held[i]=b[i+2];if(s.repeat&&!has(s.held,s.repeat))s.repeat=0;return true;
    }
    void tick(State& s,uint32_t now){if(s.repeat&&int32_t(now-s.due)>=0){int k=key(s.repeat,flags(),caps);if(repeatable(k))push(k);s.due=now+5;}}

    void relative(State& s,unsigned b,int x,int y,int z){const auto old=flags();update(s,b&7);if(x||y||((old^flags())&PointerButtons))push(K_POINTER,x,y);
        // Bounded fan-out even for malformed or very large wheel fields.
        if(z>32)z=32;if(z< -32)z=-32;while(z>0){push(K_SCROLL_UP);--z;}while(z<0){push(K_SCROLL_DOWN);++z;}}
    bool pointer(State& s,const uint8_t* b,unsigned n){if(n!=3)return false;relative(s,b[0],int(int8_t(b[1])),int(int8_t(b[2])),0);return true;}};
}
