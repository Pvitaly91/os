#include "ahci.hpp"
#include "physical.hpp"
#include "machine.h"
#include "core/hal_clock.h"
#include <string.h>
extern "C" void _ReadWriteBarrier();
#pragma intrinsic(_ReadWriteBarrier)
extern "C" void storage_checkpoint(int);
namespace os::x86::ahci {
namespace {
constexpr unsigned DmaBytes=5*4096, DataOffset=4096, MaxSectors=32;
constexpr uint32_t ST=1,FRE=16,FR=1u<<14,CR=1u<<15,TFES=1u<<30;
struct Controller;
struct Port {
    Port* next; Controller* host; volatile uint32_t* reg; uint8_t* dma;
    unsigned index; bool online,lba48,flushExt,busy; BlockDevice disk;
};
struct Controller {Controller* next; uint32_t owner; volatile uint32_t* reg; Port* ports; bool active,quarantined;};
Controller* hosts=nullptr;
uint32_t phys(const void* p){return reinterpret_cast<uint32_t>(p);}
bool wait(volatile uint32_t& r,uint32_t mask,uint32_t value,const Controller* host=nullptr){
    const auto start=hal_clock_now();auto prev=start;unsigned stagnant=0;
    for(unsigned i=0;;++i){
        if(host&&host->quarantined)return false;
        if((r&mask)==value)return true;
        if(!(i&255)){const auto now=hal_clock_now();
            if(now-start>=500000000u|| (now==prev&&++stagnant>=4096))return false;
            if(now!=prev)stagnant=0;prev=now;storage_checkpoint(1);}
    }
}
bool stop(volatile uint32_t* r){
    r[6]&=~ST;if(!wait(r[6],CR,0))return false;
    r[6]&=~FRE;return wait(r[6],FR,0);
}
bool command(Port& p,uint8_t op,Sector lba,unsigned sectors,unsigned bytes,bool write){
    auto* r=p.reg;
    if(p.host->quarantined||p.busy||!p.dma||r[14]||r[13]||!wait(r[8],0x88,0,p.host)){p.online=false;return false;}
    p.busy=true;
    auto* header=reinterpret_cast<uint32_t*>(p.dma);
    auto* table=p.dma+1280;
    memset(header,0,32);memset(table,0,144);
    header[0]=5|(write?64:0)|(bytes?1u<<16:0);
    header[2]=phys(table);
    table[0]=0x27;table[1]=0x80;table[2]=op;
    table[4]=uint8_t(lba);table[5]=uint8_t(lba>>8);table[6]=uint8_t(lba>>16);
    if(op==0xc8||op==0xca)table[7]=uint8_t(0x40|((lba>>24)&15));
    else if(op==0x25||op==0x35){table[7]=0x40;table[8]=uint8_t(lba>>24);table[9]=uint8_t(lba>>32);table[10]=uint8_t(lba>>40);}
    table[12]=uint8_t(sectors);table[13]=uint8_t(sectors>>8);
    if(bytes){auto* prdt=reinterpret_cast<uint32_t*>(table+128);prdt[0]=phys(p.dma+DataOffset);prdt[3]=bytes-1;}
    r[4]=0xffffffffu;r[12]=0xffffffffu;
    _ReadWriteBarrier();r[14]=1;
    const bool done=wait(r[14],1,0,p.host);
    _ReadWriteBarrier();
    const bool ok=done&&!(r[4]&TFES)&&!(r[8]&0x21)&&(!bytes||*reinterpret_cast<volatile uint32_t*>(header+1)==bytes);
    p.busy=false;
    if(!ok){p.online=false;if(!p.host->quarantined)stop(r);serial("AHCI COMMAND FAILED\r\n");}
    return ok;
}
int init(BlockDevice* d){return static_cast<Port*>(d->context)->online?0:-1;}
unsigned status(void* c){return static_cast<Port*>(c)->online?0:BLOCK_OFFLINE;}
int transfer(Port& p,Sector first,uint32_t n,uint8_t* input,const uint8_t* output){
    if(!p.online||!n||first>=p.disk.sectors||n>p.disk.sectors-first||(!input&&!output))return -1;
    while(n){
        if(!p.online||p.host->quarantined)return -1;
        const unsigned chunk=n>MaxSectors?MaxSectors:n;const unsigned bytes=chunk*512;
        if(output)memcpy(p.dma+DataOffset,output,bytes);
        if(!command(p,output?(p.lba48?0x35:0xca):(p.lba48?0x25:0xc8),first,chunk,bytes,output!=nullptr))return -1;
        if(input){memcpy(input,p.dma+DataOffset,bytes);input+=bytes;}else output+=bytes;
        first+=chunk;n-=chunk;storage_checkpoint(0);
    }
    return 0;
}
int read(void* c,Sector first,uint32_t n,uint8_t* data){return transfer(*static_cast<Port*>(c),first,n,data,nullptr);}
int write(void* c,Sector first,uint32_t n,const uint8_t* data){return transfer(*static_cast<Port*>(c),first,n,nullptr,data);}
int sync(void* c){auto& p=*static_cast<Port*>(c);return p.online&&command(p,p.flushExt?0xea:0xe7,0,0,0,false)?0:-1;}
}
bool start(uint32_t owner,uint32_t base,uint32_t bytes,Claim claim){
    auto* h=static_cast<Controller*>(allocate(sizeof(Controller),memory::Owner::Kernel));if(!h)return false;
    *h={};h->next=hosts;hosts=h;h->owner=owner;h->reg=reinterpret_cast<volatile uint32_t*>(base);
    auto* r=h->reg;
    if(r[0x24/4]&1){r[0x28/4]|=2;if(!wait(r[0x28/4],0x11,0)){serial("AHCI BIOS OWNERSHIP FAILED\r\n");return false;}}
    r[1]=(r[1]|0x80000000u)&~2u;
    const uint32_t pi=r[3],cap=r[0];
    // Never address port registers outside the reserved BAR aperture.
    const unsigned ports=(cap&31)+1;
    if(bytes<0x100+ports*0x80)return false;
    // All implemented engines must be quiescent before installing any DMA pointers.
    for(unsigned i=0;i<ports;++i)if((pi&(1u<<i))&&!stop(r+0x40+i*0x20))return false;
    h->active=true;
    for(unsigned i=0;i<ports;++i){
        if(!(pi&(1u<<i)))continue;
        auto* pr=r+0x40+i*0x20;

        pr[5]=0;pr[6]|=6;
        if((pr[10]&15)!=3)continue;
        if(!wait(pr[8],0x88,0))continue;
        if(pr[9]!=0x101)continue; // SATA ATA only; ATAPI and port multipliers excluded.
        auto* p=static_cast<Port*>(allocate(sizeof(Port),memory::Owner::Kernel));if(!p)continue;
        *p={};p->host=h;p->reg=pr;p->index=i;
        p->dma=static_cast<uint8_t*>(allocate(DmaBytes,memory::Owner::Kernel));
        if(!p->dma){release(p,memory::Owner::Kernel);continue;}
        if(!claim(owner,i,phys(p->dma),DmaBytes)){release(p->dma,memory::Owner::Kernel);release(p,memory::Owner::Kernel);continue;}
        memset(p->dma,0,DmaBytes);
        p->next=h->ports;h->ports=p;
        pr[0]=phys(p->dma);pr[1]=0;pr[2]=phys(p->dma+1024);pr[3]=0;
        pr[4]=0xffffffffu;pr[12]=0xffffffffu;pr[6]|=FRE;pr[6]|=ST;
        if(!command(*p,0xec,0,0,512,false))continue;
        const auto* w=reinterpret_cast<const uint16_t*>(p->dma+DataOffset);
        if(!(w[49]&(1<<9))||!(w[49]&(1<<8))||((w[106]&0xd000)==0x5000&&(w[117]!=256||w[118])))continue;
        p->lba48=(w[83]&0xc400)==0x4400;
        p->flushExt=p->lba48&&(w[83]&(1<<13));
        Sector n=p->lba48?Sector(w[100])|(Sector(w[101])<<16)|(Sector(w[102])<<32)|(Sector(w[103])<<48):Sector(w[60])|(Sector(w[61])<<16);
        if(!n||n>(p->lba48?(1ull<<48):(1ull<<28)))continue;
        p->disk={p,512,n,init,status,read,write,sync};p->online=true;
        logNumber("AHCI SATA DISK port=",i);logNumber(" sectorsLow=",uint32_t(n));serial("\r\n");
    }
    return true;
}
bool ready(uint32_t owner){for(auto* h=hosts;h;h=h->next)if(h->owner==owner)return h->active;return false;}
// Stable controller/port discovery order despite linked-list insertion.
Port* nth(unsigned n){
    Port* best=nullptr;uint64_t last=0;
    do{best=nullptr;uint64_t key=UINT64_MAX;
        for(auto* h=hosts;h;h=h->next)for(auto* p=h->ports;p;p=p->next){
            const uint64_t k=uint64_t(h->owner)*32+p->index;
            if(p->disk.sectors&&k>last&&k<key){best=p;key=k;}
        }
        if(!best)return nullptr;last=key;
    }while(n--);
    return best;
}
unsigned count(){unsigned n=0;for(auto* h=hosts;h;h=h->next)for(auto* p=h->ports;p;p=p->next)if(p->disk.sectors)++n;return n;}
BlockDevice* device(unsigned index){auto* p=nth(index);return p?&p->disk:nullptr;}
bool identity(unsigned index,uint32_t& owner,unsigned& port){auto* p=nth(index);if(!p)return false;owner=p->host->owner;port=p->index;return true;}
bool quarantine(uint32_t owner){
    for(auto* h=hosts;h;h=h->next)if(h->owner==owner){h->active=false;h->quarantined=true;
        for(auto* p=h->ports;p;p=p->next)p->online=false;return true;}return false;
}
bool stopAll(Disable disable){
    while(hosts){auto* h=hosts;bool stopped=true;
        if(h->quarantined){serial("AHCI QUARANTINED; DMA RETAINED\r\n");return false;}
        for(auto* p=h->ports;p;p=p->next)if(!stop(p->reg))stopped=false;
        if(!disable(h->owner)){serial("AHCI DMA STOP FAILED\r\n");return false;}
        if(!stopped)serial("AHCI PORT STOP FAILED; PCI DMA DISABLED\r\n");
        while(h->ports){auto* p=h->ports;h->ports=p->next;release(p->dma,memory::Owner::Kernel);release(p,memory::Owner::Kernel);}
        hosts=h->next;release(h,memory::Owner::Kernel);
    }
    serial("AHCI SHUTDOWN OK\r\n");return true;
}
}
