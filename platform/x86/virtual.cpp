#include "virtual.hpp"
#include "physical.hpp"
#include "modules.hpp"
#include "machine.h"
#include "boot_info.hpp"
#include "core/user_calls.hpp"
#include "core/task_api.hpp"
#include "smp_runtime.hpp"
#include "smp_lock.hpp"
#include <string.h>

extern "C" void vm_enable_paging();
extern "C" uint32_t vm_test_read(uint32_t);
extern "C" uint32_t vm_test_write(uint32_t);
extern "C" void vm_read_site(),vm_write_site(),vm_probe_resume();

namespace os::x86::vm {
namespace {
using memory::Owner;
Directory kernelDir;
// BSP is the sole directory registry writer. A scheduled AP pins its own
// directory until CR3 eviction; it cannot observe its record being recycled.
struct Space {
    Directory volatile dir;
    SpinLock heapLock;
    uint32_t resident; // writer-owned working count, in pages
    volatile uint32_t published; // atomic committed snapshot for Task Manager
};
Space spaces[app::MaxTasks+2]{};
SpinLock heapMetricsLock{};
uint32_t heapActive,heapPeak,heapTransactions;
enum class Change { Broker, ExclusiveCurrent };
uint32_t* slab;
unsigned slabPages,live;
bool enabled,probing;
uint32_t expectedAddress,expectedError;
Directory active() {
    uint32_t value;
    __asm {
        mov eax,cr3
        mov value,eax
    }
    return reinterpret_cast<Directory>(value);
}
void activate(Directory dir) {
    __asm {
        mov eax,dir
        mov cr3,eax
    }
}
void disable() {
    __asm {
        mov eax,cr0
        and eax,7ffeffffh
        mov cr0,eax
    }
    enabled=false;
}
void enable() {
    activate(kernelDir);
    vm_enable_paging();
    enabled=true;
}
uint32_t phys(const void* p) { return reinterpret_cast<uint32_t>(p); }
Space* space(Directory d){if(d)for(auto& s:spaces)if(s.dir==d)return &s;return nullptr;}
void publish(Directory d){if(auto* s=space(d))atomicExchange(s->published,s->resident);}
bool residentPte(uint32_t va,uint32_t pte){
    return va>=PrivateBase&&va<SharedBase&&(pte&(Present|User))==(Present|User)&&
        (va<LibraryBase||(pte&Write));
}
void accountData(Directory d,int32_t delta){if(delta)if(auto* s=space(d))s->resident+=delta;}
// A remotely executing task is the sole execution owner of its own CR3.
// Neither this path nor any of its rollback helpers may call smpQuiesce.
void beforeChange(Directory d,Change change){if(change==Change::Broker)smpQuiesce(d==kernelDir?0:phys(d));}
uint32_t* table(uint32_t pde) { return reinterpret_cast<uint32_t*>(pde&AddressMask); }
uint32_t* entry(Directory d,uint32_t va) {
    const auto pde=d[directoryIndex(va)];
    return pde&Present ? table(pde)+pageIndex(va) : nullptr;
}
uint32_t value(Directory d,uint32_t va) {
    auto* p=entry(d,va);
    return p ? *p : 0;
}
bool inSlab(uint32_t* p) { return slab && phys(p)-phys(slab)<slabPages*Page; }
void refresh(Directory dir) {
    if(enabled && (dir==kernelDir || active()==dir))activate(active());
}
void setPde(Directory dir,unsigned i,uint32_t pde){
    const auto old=dir[i];
    if(i>=directoryIndex(PrivateBase)&&i<directoryIndex(PrivateEnd)&&((old^pde)&Present))
        accountData(dir,pde&Present?1:-1);
    dir[i]=pde;
    // Supervisor aliases are shared, including PDEs created after a process.
    if(dir==kernelDir && i>=directoryIndex(KernelAliasBase))
        for(auto& s:spaces)if(auto d=s.dir)d[i]=pde;
}
bool freeTable(Directory dir,unsigned i,Change change=Change::Broker) {
    beforeChange(dir,change);
    auto* p=table(dir[i]);
    setPde(dir,i,0);
    // Invalidate local paging-structure caches before reusing a table frame.
    refresh(dir);
    return inSlab(p) || release(p,Owner::PageTable);
}
bool prune(Directory dir,unsigned first,unsigned last,Change change=Change::Broker) {
    bool ok=true;
    for (unsigned i=first;i<=last;++i) if (dir[i]&Present) {
        auto* p=table(dir[i]);
        unsigned n=0;
        while (n<Entries && !p[n]) ++n;
        if (n==Entries && !freeTable(dir,i,change)) ok=false;
    }
    return ok;
}
bool unmap(Directory dir,uint32_t va,uint32_t pages,Change change=Change::Broker) {
    if (!pages) return true;
    beforeChange(dir,change);
    const auto first=directoryIndex(va),last=directoryIndex(va+(pages-1)*Page);
    int32_t removed=0;
    for (uint32_t i=0;i<pages;++i,va+=Page) {
        if (auto* p=entry(dir,va)){if(residentPte(va,*p))++removed;*p=0;}
    }
    if(dir!=kernelDir)accountData(dir,-removed);
    const bool ok=prune(dir,first,last,change);
    refresh(dir);
    return ok;
}
bool map(Directory dir,uint32_t va,uint32_t pa,uint32_t pages,uint32_t flags,bool flush=true,Change change=Change::Broker) {
    if (!pages || (va&(Page-1)) || (pa&(Page-1)) ||
        pages-1>(UINT32_MAX-va)/Page || pages-1>(UINT32_MAX-pa)/Page) return false;
    for (uint32_t i=0;i<pages;++i) if (value(dir,va+i*Page)) return false;
    beforeChange(dir,change);
    int32_t added=0;
    for (uint32_t i=0;i<pages;++i) {
        const uint32_t addr=va+i*Page;
        const auto di=directoryIndex(addr);
        if (!(dir[di]&Present)) {
            auto* p=dir==kernelDir && di<slabPages ? slab+di*Entries :
                     static_cast<uint32_t*>(allocate(Page,Owner::PageTable));
            if (!p) { if(dir!=kernelDir)accountData(dir,added);unmap(dir,va,i,change); return false; }
            setPde(dir,di,phys(p)|Present|Write|(flags&User));
        }
        table(dir[di])[pageIndex(addr)]=(pa+i*Page)|Present|flags;
        if(residentPte(addr,Present|flags))++added;
    }
    if(dir!=kernelDir)accountData(dir,added);
    if(flush)refresh(dir);
    return true;
}
Directory emptySpace() {
    Space* slot=nullptr;
    for(auto& s:spaces)if(!s.dir){slot=&s;break;}
    if(!slot)return nullptr;
    auto* d=static_cast<Directory>(allocate(Page,Owner::PageTable));
    if (d) { memcpy(d,kernelDir,Page);slot->resident=slot->published=1;slot->dir=d;++live; }
    return d;
}
uint32_t gap(Directory dir,uint32_t pages,uint32_t low,uint32_t high) {
    uint32_t start=low,length=0;
    for(uint32_t va=low;va<high;){
        if(!(dir[directoryIndex(va)]&Present)){
            const uint32_t n=Entries-pageIndex(va);
            const uint32_t available=(high-va)/Page;
            const uint32_t step=n<available?n:available;
            length+=step;if(length>=pages)return start;va+=step*Page;
        }else{
            if(value(dir,va)){length=0;start=va+Page;}
            else if(++length==pages)return start;
            va+=Page;
        }
    }
    return 0;
}
// Validate every extent before modifying mappings or physical ownership.
bool freeMappedRuns(Directory dir,uint32_t va,uint32_t pages,Owner owner,Change change=Change::Broker){
    if(!pages)return true;
    beforeChange(dir,change);
    for(uint32_t i=0;i<pages;){
        const auto pte=value(dir,va+i*Page),pa=pte&AddressMask;
        const auto n=physicalOwnedPages(pa,owner);
        if(!(pte&Present) || !n || n>pages-i)return false;
        for(uint32_t j=0;j<n;++j) {
            const auto p=value(dir,va+(i+j)*Page);
            if(!(p&Present) || (p&AddressMask)!=pa+j*Page)return false;
        }
        i+=n;
    }
    for(uint32_t i=0;i<pages;){
        const auto pa=value(dir,va+i*Page)&AddressMask;
        const auto n=physicalOwnedPages(pa,owner);
        for(uint32_t j=0;j<n;++j)*entry(dir,va+(i+j)*Page)=0;
        // No CPU can still execute in this space. Flush this CPU's stale
        // translations before another allocator caller may reuse the run.
        refresh(dir);
        if(dir!=kernelDir)accountData(dir,-int32_t(n));
        if(!release(reinterpret_cast<void*>(pa),owner))return false;
        i+=n;
    }
    const bool ok=prune(dir,directoryIndex(va),directoryIndex(va+(pages-1)*Page),change);
    refresh(dir);return ok;
}
void* allocateVirtual(Directory dir,uint32_t bytes,Owner owner,uint32_t low,uint32_t high,uint32_t flags,Change change=Change::Broker){
    const auto pages=pageCount(bytes);
    if(!dir || !pages || pages>(high-low)/Page)return nullptr;
    beforeChange(dir,change);
    const uint32_t va=gap(dir,pages,low,high);
    if(!va)return nullptr;
    const auto first=directoryIndex(va),last=directoryIndex(va+(pages-1)*Page);
    uint32_t missing=0;
    for(unsigned i=first;i<=last;++i)if(!(dir[i]&Present))++missing;
    if(pages+missing>physicalFreePages()){
        block_cache_trim(0);if(pages+missing>physicalFreePages())return nullptr;
    }
    // Reserve page tables before consuming data frames. The reservation
    // prevents a large backing extent from starving its own page tables.
    for(unsigned i=first;i<=last;++i)if(!(dir[i]&Present)){
        auto* p=allocate(Page,Owner::PageTable);
        if(!p){prune(dir,first,last,change);refresh(dir);return nullptr;}
        setPde(dir,i,phys(p)|Present|Write|(flags&User));
    }
    uint32_t mapped=0;
    while(mapped<pages){
        uint32_t n=0;
        auto* backing=allocatePagesUpTo(pages-mapped,owner,n);
        if(!backing || !map(dir,va+mapped*Page,phys(backing),n,flags,false,change)){
            if(backing)release(backing,owner);
            freeMappedRuns(dir,va,mapped,owner,change);prune(dir,first,last,change);refresh(dir);return nullptr;
        }
        mapped+=n;
    }
    *entry(dir,va)|=BlockFirst;
    *entry(dir,va+(pages-1)*Page)|=BlockLast;
    refresh(dir);
    return reinterpret_cast<void*>(va);
}
uint32_t blockPages(Directory dir,void* pointer,uint32_t low,uint32_t high,uint32_t budget=UINT32_MAX){
    const auto va=phys(pointer);
    if(!dir || !inside(va,1,low,high))return 0;
    uint32_t pte=value(dir,va);
    if ((pte&(Present|BlockFirst))!=(Present|BlockFirst)) return 0;
    uint32_t pages=1;
    while (!(pte&BlockLast)) {
        if(pages>=(high-va)/Page)return 0;
        if(pages==budget)return UINT32_MAX; // not examined beyond local budget
        pte=value(dir,va+pages*Page);
        if(!(pte&Present) || (pte&BlockFirst))return 0;
        ++pages;
    }
    return pages;
}
bool releaseVirtual(Directory dir,void* pointer,Owner owner,uint32_t low,uint32_t high,Change change=Change::Broker){
    const auto pages=blockPages(dir,pointer,low,high);
    return pages&&freeMappedRuns(dir,phys(pointer),pages,owner,change);
}
// Only bounded telemetry is shared globally, never PTE updates. These guards
// do not disable BSP interrupts for a potentially large allocation.
class HeapTransaction {
    Space& s;bool locked,measured;
public:
    explicit HeapTransaction(Space& record):s(record),locked(!smpCanSchedule()||s.heapLock.tryLock()),measured(locked&&smpCanSchedule()){
        if(measured){IrqSpinGuard guard(heapMetricsLock,true);++heapTransactions;if(++heapActive>heapPeak)heapPeak=heapActive;}
    }
    ~HeapTransaction(){if(locked){atomicExchange(s.published,s.resident);if(measured){
        {IrqSpinGuard guard(heapMetricsLock,true);--heapActive;}s.heapLock.unlock();}}}
    explicit operator bool()const{return locked;}
    HeapTransaction(const HeapTransaction&)=delete;
    HeapTransaction& operator=(const HeapTransaction&)=delete;
};
void* allocateHeap(Directory dir,uint32_t bytes,uint32_t id){
    auto* s=space(dir);if(!s||!id)return nullptr;
    HeapTransaction tx(*s);if(!tx)return nullptr;
    return allocateVirtual(dir,bytes,memory::taskOwner(id),HeapBase,HeapEnd,Write|User,
        active()==dir?Change::ExclusiveCurrent:Change::Broker);
}
bool releaseHeap(Directory dir,void* ptr,uint32_t id){
    auto* s=space(dir);if(!s||!id)return false;
    HeapTransaction tx(*s);if(!tx)return false;
    return releaseVirtual(dir,ptr,memory::taskOwner(id),HeapBase,HeapEnd,
        active()==dir?Change::ExclusiveCurrent:Change::Broker);
}
uint32_t physicalAt(uint32_t source){
    if(!kernelAliasAddress(source))return source;
    const auto p=value(kernelDir,source);
    return (p&(Present|User))==Present?(p&AddressMask)|(source&(Page-1)):0;
}
bool mapBuffer(Directory dir,uint32_t va,uint32_t source,uint32_t pages,uint32_t flags){
    if(!kernelAliasAddress(source))return map(dir,va,source,pages,flags);
    if(!inside(source,pages,KernelAliasBase,KernelAliasEnd))return false;
    uint32_t mapped=0;
    while(mapped<pages){
        const uint32_t pa=physicalAt(source+mapped*Page);
        uint32_t n=1;
        if(!pa){unmap(dir,va,mapped);return false;}
        while(n<pages-mapped && physicalAt(source+(mapped+n)*Page)==pa+n*Page)++n;
        if(!map(dir,va+mapped*Page,pa,n,flags,false)){unmap(dir,va,mapped);return false;}
        mapped+=n;
    }
    refresh(dir);return true;
}
bool probe(uint32_t addr,bool write) {
    expectedAddress=addr; expectedError=write ? 3 : 0;
    probing=true;
    const bool ok=(write ? vm_test_write(addr) : vm_test_read(addr))!=0;
    probing=false;
    return ok;
}
bool selfTest() {
    // Same virtual address resolves to independently owned, zeroed pages.
    constexpr uint32_t aId=0x7ffffffdu,bId=0x7ffffffeu;
    auto a=emptySpace(),b=emptySpace();
    bool ok=false;
    void* x=a ? allocateHeap(a,Page+1,aId) : nullptr;
    void* y=b ? allocateHeap(b,Page+1,bId) : nullptr;
    if (x && y && x==y && (value(a,phys(x))&AddressMask)!=(value(b,phys(y))&AddressMask) &&
        map(a,ImageBase,value(a,phys(x))&AddressMask,1,User)) {
        activate(a);
        auto* v=static_cast<volatile uint32_t*>(x);
        ok=v[0]==0 && v[1024]==0 && !releaseCurrent(reinterpret_cast<void*>(phys(x)+Page),aId);
        v[0]=0x13579bdf; v[1024]=0xa5a5;
        activate(b);
        ok=ok && v[0]==0 && v[1024]==0;
        v[0]=0x2468ace0; v[1024]=0x5a5a;
        activate(a);
        ok=ok && v[0]==0x13579bdf && v[1024]==0xa5a5 && probe(StackBase-Page,false) && probe(ImageBase,true);
        activate(b);
        ok=ok && v[0]==0x2468ace0 && v[1024]==0x5a5a;
        ok=releaseHeap(b,y,bId) && ok;
        ok=probe(phys(y),false) && ok;
        y=nullptr;
        activate(kernelDir);
        ok=probe(0,false) && probe(module::KernelBase+Page,true) && ok;
    }
    activate(kernelDir);
    // Create an alias *after* both address spaces exist. It must be visible
    // in both as supervisor data, and disappear from both when released.
    if(a && b){
        auto* alias=static_cast<volatile uint32_t*>(allocateKernel(Page+1,Owner::Kernel));
        if(alias){
            const auto va=phys(const_cast<uint32_t*>(alias));
            activate(a);alias[1024]=0x89abcdefu;
            const bool protectedAlias=!userRange(va,Page+1,true) && !(a[directoryIndex(va)]&User);
            activate(b);
            ok=ok && protectedAlias && alias[1024]==0x89abcdefu && !(value(b,va)&User);
            ok=releaseKernel(const_cast<uint32_t*>(alias),Owner::Kernel) && ok;
            ok=ok && !value(a,va) && !value(b,va);
            activate(kernelDir);
        }else ok=false;
    }
    if (x && !releaseHeap(a,x,aId)) ok=false;
    if (y && !releaseHeap(b,y,bId)) ok=false;
    if (a && !destroy(a)) ok=false;
    if (b && !destroy(b)) ok=false;
    return ok;
}
}

bool faultProbe(uint32_t& ip,uint32_t error,uint32_t address) {
    if (!probing || address!=expectedAddress || error!=expectedError ||
        ip!=phys(expectedError ? reinterpret_cast<void*>(&vm_write_site) :
                               reinterpret_cast<void*>(&vm_read_site))) return false;
    probing=false;
    ip=phys(reinterpret_cast<void*>(&vm_probe_resume));
    return true;
}
Directory kernel() { return kernelDir; }
bool initialize() {
    kernelDir=static_cast<Directory>(allocate(Page,Owner::PageTable));
    if (!kernelDir) return false;
    uint32_t base,pages;
    slabPages=1;
    for (unsigned i=0;physicalRegion(i,base,pages);++i) {
        const auto last=directoryIndex(base+(pages-1)*Page)+1;
        if (last>slabPages) slabPages=last;
    }
    slab=static_cast<uint32_t*>(allocate(slabPages*Page,Owner::PageTable));
    bool ok=slab && map(kernelDir,Page,Page,255,Write);
    for (unsigned i=0;ok && physicalRegion(i,base,pages);++i)
        ok=map(kernelDir,base,base,pages,Write);
    // The HAL maps only firmware-declared timer MMIO after VM initialization.
    const auto* header=reinterpret_cast<const uint8_t*>(module::KernelBase);
    const auto bytes=module::word(header,module::Size);
    const auto writable=module::word(header,4);
    if(ok)ok=map(kernelDir,module::KernelBase,module::KernelBase,(bootReservedEnd()-module::KernelBase)/Page,Write);
    if (!ok || writable<8192 || writable>bytes || (writable&(Page-1))) {
        shutdown(); return false;
    }
    for (uint32_t off=0;off<writable;off+=Page) *entry(kernelDir,module::KernelBase+off)&=~Write;
    enable();
    if (!selfTest()) {
        serial("VMM ERROR self-test\r\n"); shutdown(); return false;
    }
    logNumber("VMM READY cr3=",phys(kernelDir));
    logNumber(" ramTables=",slabPages); serial(" WP=1\r\n");
    serial("VMM PROBE PASS address spaces, guard, null, readonly, unmap\r\n");
    serial("VMM ALIAS PASS cross-CR3 supervisor mapping and cleanup\r\n");
    return true;
}
Directory create(void* image,uint32_t bytes,uint32_t writable,void* stack,uint32_t stackBytes,uint32_t reserved) {
    if (!inside(ImageBase,pageCount(bytes),ImageBase,StackBase-Page) ||
        writable>bytes || (writable&(Page-1)) || reserved>=stackBytes || (reserved&(Page-1)) ||
        !inside(StackBase,pageCount(stackBytes),StackBase,HeapBase-Page)) return nullptr;
    auto d=emptySpace();
    if (!d) return nullptr;
    const auto readonly=writable/Page,total=pageCount(bytes);
    if ((readonly && !mapBuffer(d,ImageBase,phys(image),readonly,User)) ||
        (total>readonly && !mapBuffer(d,ImageBase+writable,phys(image)+writable,total-readonly,Write|User)) ||
        !mapBuffer(d,StackBase+reserved,phys(stack)+reserved,pageCount(stackBytes-reserved),Write|User)) {
        destroy(d); return nullptr;
    }
    publish(d);return d;
}
bool userRange(uint32_t address,uint32_t bytes,bool write) {
    if (!bytes || !privateAddress(address) || bytes>PrivateEnd-address) return false;
    auto dir=active();
    const uint32_t last=(address+bytes-1)&AddressMask;
    const uint32_t need=Present|User|(write ? Write : 0);
    for (uint32_t va=address&AddressMask;;va+=Page) {
        if ((dir[directoryIndex(va)]&need)!=need || (value(dir,va)&need)!=need) return false;
        if (va==last) return true;
    }
}
// Reference walk only after the target is quiescent. Never used for live
// Task Manager sampling, where an AP could free a private page table.
static uint32_t residentWalk(Directory dir){
    uint32_t pages=1;
    for(unsigned i=directoryIndex(PrivateBase);i<directoryIndex(PrivateEnd);++i)if(dir[i]&Present){
        ++pages;if(i>=directoryIndex(SharedBase))continue;
        const auto* p=table(dir[i]);
        for(unsigned j=0;j<Entries;++j)if(residentPte((i<<22)|(j<<12),p[j]))++pages;
    }
    return pages;
}
bool destroy(Directory d) {
    if (!d || d==kernelDir || (enabled && active()==d)) return false;
    smpQuiesce(phys(d));
    auto* slot=space(d);
    if(!slot)return false;
    bool ok=slot->resident==residentWalk(d)&&!slot->heapLock.value;
    if(!ok)serial("VMM ERROR resident accounting or heap ownership\r\n");
    for (unsigned i=directoryIndex(PrivateBase);i<directoryIndex(PrivateEnd);++i)
        if ((d[i]&Present) && !freeTable(d,i)) ok=false;
    slot->dir=nullptr;slot->resident=slot->published=0;--live;
    return release(d,Owner::PageTable) && ok;
}
int mapMmio(uint32_t physical,uint32_t bytes) {
    const auto pages=pageCount(bytes);
    if (!kernelDir || (live&&(physical<KernelAliasEnd||pages!=1)) || !pages || physical<0x100000 || (physical&(Page-1)) ||
        pages-1>(UINT32_MAX-physical)/Page) return 0;
    const auto last=physical+(pages-1)*Page;
    if (physical<KernelAliasEnd && last>=PrivateBase) return 0;
    if(pages==1 && (value(kernelDir,physical)&Present))
        return (value(kernelDir,physical)&(AddressMask|Present|Write|User|Uncached))==
            (physical|Present|Write|Uncached);
    return map(kernelDir,physical,physical,pages,Write|Uncached);
}
void* allocateCurrent(uint32_t bytes,uint32_t id) { return allocateHeap(active(),bytes,id); }
bool releaseCurrent(void* p,uint32_t id) { return releaseHeap(active(),p,id); }
// This is a latency budget for the IRQ-off AP trap, not an API allocation
// limit. Larger requests (including freeing an existing large block) use
// the unchanged BSP path with all of the available address space and RAM.
constexpr uint32_t RemoteHeapPages=256;
bool tryAllocateRemote(Directory dir,uint32_t bytes,uint32_t id,uint32_t& result){
    if(dir!=active()||!id||pageCount(bytes)>RemoteHeapPages)return false;
    auto* s=space(dir);if(!s)return false;
    HeapTransaction tx(*s);if(!tx)return false;
    result=phys(allocateVirtual(dir,bytes,memory::taskOwner(id),HeapBase,HeapEnd,Write|User,Change::ExclusiveCurrent));
    return true;
}
bool tryReleaseRemote(Directory dir,uint32_t address,uint32_t id,uint32_t& result){
    if(dir!=active()||!id)return false;
    auto* s=space(dir);if(!s)return false;
    HeapTransaction tx(*s);if(!tx)return false;
    const auto pages=blockPages(dir,reinterpret_cast<void*>(address),HeapBase,HeapEnd,RemoteHeapPages);
    if(pages==UINT32_MAX)return false;
    result=pages&&freeMappedRuns(dir,address,pages,memory::taskOwner(id),Change::ExclusiveCurrent);
    return true;
}
void* allocateKernel(uint32_t bytes,Owner owner){
    return enabled?allocateVirtual(kernelDir,bytes,owner,KernelAliasBase,KernelAliasEnd,Write):nullptr;
}
bool releaseKernel(void* p,Owner owner){
    return enabled && releaseVirtual(kernelDir,p,owner,KernelAliasBase,KernelAliasEnd);
}
Directory current() { return active(); }
// Attributable physical pages: private mappings and page-table overhead.
// Shared backing is accounted once by the shared-memory owner, and shared
// readonly library code is included only in the system-wide allocator total.
uint32_t residentKiB(Directory dir) {
    auto* s=space(dir);return s?s->published*4:0;
}
namespace {
bool libraryLayout(unsigned slot,uint32_t code,uint32_t data,uint32_t bytes,uint32_t ro) {
    return slot<LibrarySlots && bytes>0 && bytes<=LibraryStride-Page && ro>=2*Page && ro<=bytes &&
        !((bytes|ro|code|data)&(Page-1)) && code && (ro==bytes || data);
}
}
bool mapLibrary(unsigned slot,uint32_t code,uint32_t data,uint32_t bytes,uint32_t ro) {
    auto dir=active();
    if(!dir || dir==kernelDir || !libraryLayout(slot,code,data,bytes,ro))return false;
    const auto va=LibraryBase+slot*LibraryStride;
    if(!mapBuffer(dir,va,code,ro/Page,User)){publish(dir);return false;}
    if(ro<bytes && !mapBuffer(dir,va+ro,data,(bytes-ro)/Page,Write|User)) {
        unmap(dir,va,ro/Page);publish(dir);return false;
    }
    publish(dir);return true;
}
bool unmapLibrary(Directory dir,unsigned slot,uint32_t code,uint32_t data,uint32_t bytes,uint32_t ro) {
    if(!dir || dir==kernelDir || !libraryLayout(slot,code,data,bytes,ro))return false;
    const auto va=LibraryBase+slot*LibraryStride;
    for(uint32_t off=0;off<bytes;off+=Page) {
        const auto pte=value(dir,va+off);
        const auto pa=physicalAt(off<ro?code+off:data+off-ro);
        const auto flags=Present|User|(off<ro?0:Write);
        if((pte&(AddressMask|Present|User|Write|BlockFirst|BlockLast))!=(pa|flags))return false;
    }
    const bool ok=unmap(dir,va,bytes/Page);publish(dir);return ok;
}
static_assert(SharedBase+user::SharedSlots*user::SharedStride==PrivateEnd,"shared range");
bool mapShared(unsigned slot,uint32_t physical,uint32_t bytes,bool write) {
    auto d=active();
    if (!d || d==kernelDir || slot>=user::SharedSlots || !bytes || bytes>user::SharedMaxBytes) return false;
    const bool ok=mapBuffer(d,SharedBase+slot*user::SharedStride,physical,pageCount(bytes),User|(write?Write:0));
    publish(d);return ok;
}
static bool unmapSharedImpl(Directory d,unsigned slot,uint32_t physical,uint32_t bytes,Change change) {
    if (!d || d==kernelDir || slot>=user::SharedSlots || !bytes || bytes>user::SharedMaxBytes) return false;
    const auto va=SharedBase+slot*user::SharedStride,pages=pageCount(bytes);
    for (uint32_t i=0;i<pages;++i) {
        const auto pte=value(d,va+i*Page);
        if ((pte&(Present|User|BlockFirst|BlockLast))!=(Present|User) ||
            (pte&AddressMask)!=physicalAt(physical+i*Page)) return false;
    }
    const bool ok=unmap(d,va,pages,change);publish(d);return ok;
}
bool unmapShared(Directory d,unsigned slot,uint32_t physical,uint32_t bytes) {
    return unmapSharedImpl(d,slot,physical,bytes,Change::Broker);
}
// The AP holds the exclusive CR3 lease. No kernel aliases are modified.
bool tryMapSharedRemote(Directory d,unsigned slot,uint32_t physical,uint32_t bytes,bool write,bool& ok) {
    if(d!=active()||!d||d==kernelDir||slot>=user::SharedSlots||!bytes||
       pageCount(bytes)>RemoteHeapPages||kernelAliasAddress(physical))return false;
    auto* s=space(d);if(!s)return false;
    HeapTransaction tx(*s);if(!tx)return false;
    ok=map(d,SharedBase+slot*user::SharedStride,physical,pageCount(bytes),User|(write?Write:0),true,Change::ExclusiveCurrent);
    return true;
}
bool tryUnmapSharedRemote(Directory d,unsigned slot,uint32_t physical,uint32_t bytes,bool& ok) {
    if(d!=active()||!d||d==kernelDir||slot>=user::SharedSlots||!bytes||
       pageCount(bytes)>RemoteHeapPages||kernelAliasAddress(physical))return false;
    auto* s=space(d);if(!s)return false;
    HeapTransaction tx(*s);if(!tx)return false;
    ok=unmapSharedImpl(d,slot,physical,bytes,Change::ExclusiveCurrent);return true;
}
bool shutdown() {
    if (!kernelDir) return true;
    if (live||heapActive) return false;
    if (enabled) { activate(kernelDir); disable(); }
    bool ok=true;
    for (unsigned i=0;i<Entries;++i)
        if ((kernelDir[i]&Present) && !freeTable(kernelDir,i)) ok=false;
    if (slab && !release(slab,Owner::PageTable)) ok=false;
    if (!release(kernelDir,Owner::PageTable)) ok=false;
    kernelDir=nullptr; slab=nullptr;
    logNumber("VMM CONCURRENT transactions=",heapTransactions);logNumber(" maxActive=",heapPeak);serial("\r\n");
    serial("VMM EXIT live=0\r\n");
    return ok;
}
}
