#pragma once
#include <stdint.h>
#include <string.h>

namespace os::resource {
enum Kind:uint32_t { Io=1, Mmio, Irq, DmaChannel, DmaBuffer };
enum Flags:uint32_t { Fixed=1, Firmware=2, Estimated=4, Assigned=8, Hint=16, Conflict=32, Shared=64 };
enum CatalogFlags:uint32_t { Incomplete=1 };
struct Record {
    uint32_t owner,kind,flags,slot;
    uint64_t base,size;
};
struct Catalog {uint32_t count,flags;};
struct ReadRequest {uint32_t index,out;};
static_assert(sizeof(Record)==32&&sizeof(Catalog)==8&&sizeof(ReadRequest)==8,"resource ABI");
inline bool valid(const Record& r){
    if(!r.owner||!r.size||r.base>UINT64_MAX-r.size)return false;
    const auto end=r.base+r.size;
    switch(r.kind){
    case Io:return end<=0x10000;
    case Irq:return r.size==1&&end<=256;
    case DmaChannel:return r.size==1&&end<=8&&r.base!=4;
    case DmaBuffer:return end<=0x100000000ull;
    case Mmio:return true;
    default:return false;
    }
}
inline bool overlaps(const Record& a,const Record& b){
    return a.kind==b.kind&&!( (a.flags|b.flags)&Hint)&&
        a.base<b.base+b.size&&b.base<a.base+a.size&&
        !(a.kind==Irq&&(a.flags&b.flags&Shared));
}
class Ledger {
    using Allocate=void*(*)(uint32_t);
    using Release=void(*)(void*);
    Record* data=nullptr;
    uint32_t count=0,capacity=0,flags=0;
    bool insert(const Record& r,Allocate alloc,Release release){
        if(count==capacity){
            const uint32_t next=capacity?capacity*2:32;
            if(next<capacity||next>UINT32_MAX/sizeof(Record)){flags|=Incomplete;return false;}
            auto* p=static_cast<Record*>(alloc(next*sizeof(Record)));
            if(!p){flags|=Incomplete;return false;}
            if(data){memcpy(p,data,count*sizeof(Record));release(data);}
            data=p;capacity=next;
        }
        data[count++]=r;return true;
    }
public:
    Ledger()=default;
    Ledger(const Ledger&)=delete;
    Ledger& operator=(const Ledger&)=delete;
    Catalog catalog()const{return {count,flags};}
    void markIncomplete(){flags|=Incomplete;}
    bool blocked(const Record& r)const{
        if(!valid(r))return true;
        for(uint32_t i=0;i<count;++i)if(overlaps(r,data[i]))return true;
        return false;
    }
    bool observe(const Record& r,Allocate alloc,Release release){
        if(!valid(r)){markIncomplete();return false;}
        return insert(r,alloc,release);
    }
    bool claim(const Record& r,Allocate alloc,Release release){
        return !flags&&!blocked(r)&&insert(r,alloc,release);
    }
    // Replace only this owner's previously estimated BAR, after sizing.
    bool refine(const Record& r){return relocateEstimate(r,r.base);}
    bool relocateEstimate(const Record& r,uint64_t previous){
        if(flags||!valid(r)||(r.flags&(Estimated|Hint|Conflict)))return false;
        uint32_t n=count;
        for(uint32_t i=0;i<count;++i)
            if(data[i].owner==r.owner&&data[i].kind==r.kind&&data[i].slot==r.slot){
                if(n!=count||!(data[i].flags&Estimated)||data[i].base!=previous)return false;
                n=i;
            }
        if(n==count)return false;
        for(uint32_t i=0;i<count;++i)if(i!=n&&overlaps(r,data[i]))return false;
        data[n]=r;return true;
    }
    bool read(uint32_t i,Record& out)const{
        if(i>=count)return false;
        out=data[i];
        for(uint32_t j=0;j<count;++j)if(j!=i&&overlaps(out,data[j])){out.flags|=Conflict;break;}
        return true;
    }
    bool usable(uint32_t owner,uint32_t kind,uint32_t slot)const{
        if(flags)return false;
        Record r{};
        for(uint32_t i=0;i<count;++i)if(data[i].owner==owner&&data[i].kind==kind&&data[i].slot==slot)
            return read(i,r)&&!(r.flags&(Conflict|Estimated|Hint));
        return false;
    }
    // All bounds are exclusive; size/alignment can be independent.
    bool firstFit(uint32_t owner,uint32_t kind,uint64_t low,uint64_t end,uint64_t size,uint64_t align,uint64_t& base)const{
        if(flags||!size||!align||(align&(align-1))||low>=end||low>UINT64_MAX-(align-1))return false;
        auto p=(low+align-1)&~(align-1);
        while(p<end&&size<=end-p){
            Record r{owner,kind,Assigned,0,p,size};
            if(!valid(r))return false;
            uint64_t next=p;
            for(uint32_t i=0;i<count;++i)if(overlaps(r,data[i])&&data[i].base+data[i].size>next)next=data[i].base+data[i].size;
            if(next==p){base=p;return true;}
            if(next>UINT64_MAX-(align-1))return false;
            p=(next+align-1)&~(align-1);
        }
        return false;
    }
    void remove(uint32_t owner,uint32_t kind=0){
        uint32_t n=0;
        for(uint32_t i=0;i<count;++i)if(data[i].owner!=owner||(kind&&data[i].kind!=kind))data[n++]=data[i];
        count=n;
    }
    void clear(Release release){if(data)release(data);data=nullptr;count=capacity=flags=0;}
};
}
