#include "core/memory.hpp"
#include <stddef.h>

namespace os::memory {
bool PagePool::prepare(const Range* map,uint32_t count,uint32_t firstAddress,uint64_t limit) {
    frames=nullptr;regions=blocks=total=used=peak=frameCount=metadata=calls=failures=searches=largestUpper=0;head=None;
    if (!map || !count || count>MaxRanges) return false;
    // Sweep the boundaries in byte units before rounding. This preserves a
    // page covered by adjacent RAM descriptors and excludes even a one-byte
    // reserved overlap. Use 64-bit exclusive ends so 4 GiB cannot wrap.
    uint64_t pos=firstAddress<PageSize ? PageSize : firstAddress;
    if (limit>(uint64_t(1)<<32) || limit<=pos) return false;
    uint64_t start=0;
    for (;;) {
        uint64_t next=limit;
        bool ram=false,blocked=false;
        for (uint32_t i=0;i<count;++i) {
            const auto& r=map[i];
            if (!(r.attributes&1) || !r.length || r.base>=limit) continue;
            if (r.base>pos) {
                if (r.base<next) next=r.base;
                continue;
            }
            const uint64_t end=r.length>limit-r.base ? limit : r.base+r.length;
            if (end<=pos) continue;
            if (end<next) next=end;
            if (r.type==1 && r.attributes==1) ram=true;
            else blocked=true;
        }
        if (ram && !blocked) {
            if (!start) start=pos;
        } else if (start) {
            const uint32_t lo=uint32_t((start+PageSize-1)/PageSize),hi=uint32_t(pos/PageSize);
            if (lo<hi) {
                if(regions==MaxRanges)return false;
                available[regions++]={lo,hi,frameCount};frameCount+=hi-lo;
            }
            start=0;
        }
        if (pos==limit) break;
        pos=next;
    }
    return frameCount!=0;
}

const PagePool::Span* PagePool::spanForIndex(uint32_t index) const {
    if(index>=frameCount)return nullptr;
    unsigned lo=0,hi=regions;
    while(lo+1<hi){const unsigned mid=(lo+hi)/2;if(available[mid].index<=index)lo=mid;else hi=mid;}
    return &available[lo];
}
uint32_t PagePool::indexOf(uint32_t address) const {
    if(address&(PageSize-1))return None;
    const uint32_t page=address/PageSize;
    unsigned lo=0,hi=regions;
    while(lo<hi){
        const unsigned mid=(lo+hi)/2;const auto& s=available[mid];
        if(page<s.begin)hi=mid;
        else if(page>=s.end)lo=mid+1;
        else return s.index+page-s.begin;
    }
    return None;
}
uint32_t PagePool::addressOf(uint32_t index) const {
    const auto* s=spanForIndex(index);return s?(s->begin+index-s->index)*PageSize:0;
}
uint32_t PagePool::metadataAddress() const {
    const uint32_t pages=(metadataBytes()+PageSize-1)/PageSize;
    uint32_t best=0,base=0;
    for(unsigned i=0;i<regions;++i){
        const auto& s=available[i];const uint32_t length=s.end-s.begin;
        if(length>pages && length>best){best=length;base=(s.end-pages)*PageSize;}
    }
    return base;
}
bool PagePool::attach(void* storage,uint32_t bytes,uint32_t reserveBase,uint32_t reservePages) {
    if(frames || !frameCount || !storage || (reinterpret_cast<size_t>(storage)&3) || bytes<metadataBytes())return false;
    const uint32_t reserved=reservePages?indexOf(reserveBase):None;
    if(reservePages){
        const auto* s=spanForIndex(reserved);
        if(!s || reservePages>s->index+s->end-s->begin-reserved ||
           reservePages>=frameCount || uint64_t(reservePages)*PageSize<metadataBytes())return false;
    }
    frames=static_cast<Frame*>(storage);metadata=reservePages;total=frameCount-metadata;
    for(uint32_t i=0;i<frameCount;++i)frames[i]={};
    uint32_t* next=&head;
    auto freeRange=[&](uint32_t index,uint32_t length){
        if(!length)return;
        *next=index;frames[index]={Free|length,None};next=&frames[index].link;
        if(length>largestUpper)largestUpper=length;
    };
    for(unsigned i=0;i<regions;++i){
        const auto& s=available[i];const uint32_t begin=s.index,end=begin+s.end-s.begin;
        if(reservePages && reserved>=begin && reserved<end){
            freeRange(begin,reserved-begin);
            frames[reserved]={Reserved|reservePages,0};
            freeRange(reserved+reservePages,end-reserved-reservePages);
        }else freeRange(begin,end-begin);
    }
    return total!=0;
}
uint32_t PagePool::take(uint32_t pages,Owner owner,bool partial,uint32_t& granted) {
    granted=0;++calls;
    if(!frames || !pages || head==None || (!partial && (pages>total-used || pages>largestUpper))){++failures;return 0;}
    uint32_t* link=&head;
    uint32_t* best=nullptr;uint32_t bestLength=0;
    for(;*link!=None;link=&frames[*link].link){
        ++searches;const uint32_t n=frames[*link].length&CountMask;
        if(n>=pages){best=link;bestLength=n;break;}
        if(partial && n>bestLength){best=link;bestLength=n;if(n==largestUpper)break;}
    }
    // A full unsuccessful search tightens the upper bound. Subsequent
    // scattered allocations can stop at this known maximum instead of
    // rescanning hundreds of equal-sized holes.
    if(partial && bestLength<pages)largestUpper=bestLength;
    if(!best){++failures;return 0;}
    const uint32_t index=*best,next=frames[index].link;
    granted=pages<bestLength?pages:bestLength;
    if(granted<bestLength){
        const auto tail=index+granted;
        frames[tail]={Free|(bestLength-granted),next};*best=tail;
    }else *best=next;
    frames[index]={granted,uint32_t(owner)};
    ++blocks;used+=granted;if(peak<used)peak=used;
    return addressOf(index);
}
uint32_t PagePool::allocate(uint32_t bytes,Owner owner) {
    uint32_t granted;return take(bytes?(bytes-1)/PageSize+1:0,owner,false,granted);
}
uint32_t PagePool::allocateUpTo(uint32_t pages,Owner owner,uint32_t& granted) {
    return take(pages,owner,true,granted);
}
uint32_t PagePool::ownedPages(uint32_t address,Owner owner) const {
    if(!frames)return 0;
    const uint32_t i=indexOf(address);
    if(i==None)return 0;
    const auto& f=frames[i];
    return !(f.length&(Free|Reserved)) && f.link==uint32_t(owner)?f.length:0;
}
uint32_t PagePool::releaseIndex(uint32_t i) {
    uint32_t length=frames[i].length;used-=length;--blocks;
    const auto* s=spanForIndex(i);
    uint32_t* link=&head;uint32_t prev=None;
    while(*link!=None && *link<i){prev=*link;link=&frames[prev].link;}
    const uint32_t next=*link;
    frames[i]={Free|length,next};*link=i;
    if(next!=None && i+length==next && spanForIndex(next)==s){
        length+=frames[next].length&CountMask;
        frames[i]={Free|length,frames[next].link};frames[next]={};
    }
    if(prev!=None && prev+(frames[prev].length&CountMask)==i && spanForIndex(prev)==s){
        frames[prev]={Free|((frames[prev].length&CountMask)+length),frames[i].link};
        frames[i]={};
        if((frames[prev].length&CountMask)>largestUpper)largestUpper=frames[prev].length&CountMask;
    }
    if(length>largestUpper)largestUpper=length;
    return i+length;
}
bool PagePool::release(uint32_t address,Owner owner) {
    if(!ownedPages(address,owner))return false;
    releaseIndex(indexOf(address));return true;
}
uint32_t PagePool::releaseAll(Owner owner) {
    if(!frames)return 0;
    uint32_t removed=0;
    for(uint32_t i=0;i<frameCount;){
        const auto f=frames[i];const uint32_t n=f.length&CountMask;
        if(n && !(f.length&(Free|Reserved)) && f.link==uint32_t(owner)){i=releaseIndex(i);++removed;}
        else i+=n?n:1;
    }
    return removed;
}
MemoryStats PagePool::stats() const {
    constexpr uint32_t unit=PageSize/1024;
    uint32_t largest=0;
    if(frames)for(uint32_t i=head;i!=None;i=frames[i].link){
        const uint32_t n=frames[i].length&CountMask;if(n>largest)largest=n;
    }
    return {total*unit,(total-used)*unit,largest*unit,peak*unit,blocks};
}
MemoryDetails PagePool::details() const {
    MemoryDetails d{};d.managedPages=total;d.freePages=total-used;d.reservedPages=metadata;
    d.metadataBytes=metadataBytes();d.allocations=calls;d.failedAllocations=failures;d.searchSteps=searches;
    if(!frames)return d;
    for(uint32_t i=0;i<frameCount;){
        const auto f=frames[i];const uint32_t n=f.length&CountMask;
        if(f.length&Free){++d.freeExtents;if(n>d.largestPages)d.largestPages=n;}
        else if(n && !(f.length&Reserved))d.ownerPages[f.link==uint32_t(Owner::FileCache)?uint32_t(Owner::Kernel):f.link<8?f.link:8]+=n;
        i+=n?n:1;
    }
    return d;
}
}
