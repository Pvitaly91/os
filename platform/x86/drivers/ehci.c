// EHCI USB 2.0 high-speed root host. Uses the common USB Host ABI.
#include "core/devices.h"
#include "io.h"
#include <string.h>

enum { CMD=0, STS=4, INTR=8, FRINDEX=12, SEGMENT=16, PERIODIC=20, ASYNC=24,
       CONFIG=0x40, PORT=0x44 };
enum { RUN=1, RESET=2, PSE=16, ASE=32, HALTED=1u<<12, PSS=1u<<14, ASS=1u<<15 };
enum { CONNECT=1, CSC=2, ENABLE=4, PEC=8, OVERCURRENT=16, OCC=32, SUSPEND=128,
       PORTRESET=256, POWER=4096, OWNER=8192, CHANGES=CSC|PEC|OCC };
enum { PID_SETUP=0x2d, PID_IN=0x69, PID_OUT=0xe1, MAX_PORTS=15, EP_SLOTS=128, DEVICE_SLOTS=127,
       MAX_TRANSFER=4096, TERMINATE=1, QH_LINK=2, ACTIVE=128, TD_HALTED=64 };
typedef struct { volatile uint32_t next,alt,token,buffer[5],high[5];uint32_t pad[3]; } Qtd;
typedef struct { volatile uint32_t link,characteristics,capabilities,current,next,alt,token,buffer[5],high[5]; } Qh;
_Static_assert(sizeof(Qtd)==64 && sizeof(Qh)==68,"EHCI descriptor layout");
__declspec(align(4096)) static volatile uint32_t frames[1024];
__declspec(align(32)) static Qtd td;
__declspec(align(32)) static Qh qh;
__declspec(align(4096)) static volatile uint8_t bounce[1024];
typedef struct { unsigned used,speed,address,packet0,root,parent,port,hubPorts; } Device;
typedef struct { unsigned used,device,number,type,direction,packet,interval,toggle,poison; } Endpoint;
typedef struct { unsigned stage; uint32_t due; } PortReset;
static Device dev[DEVICE_SLOTS];static Endpoint ep[EP_SLOTS];static PortReset resets[MAX_PORTS];
static uint32_t slot,identity,bar,controller,ports,base,capbase,companion,powerControl,powerDue;
static const OsInterrupts* clockApi;
static unsigned fatal;
static struct { unsigned active,finished,stage,packetBytes,pid,toggle,internal;
    uint32_t ticket,endpoint,deadline,actual,status; UsbTransfer transfer;
} job;
static unsigned addressPending;static uint32_t addressDue;
static uint32_t in32(uint16_t p){uint32_t v;__asm {mov dx,p
    in eax,dx
    mov v,eax}return v;}
static void out32(uint16_t p,uint32_t v){__asm {mov dx,p
    mov eax,v
    out dx,eax}}
static uint32_t rd(unsigned reg){return *(volatile uint32_t*)(base+reg);}
static void wr(unsigned reg,uint32_t v){*(volatile uint32_t*)(base+reg)=v;}
static uint32_t ticks(void){InterruptStats s;clockApi->stats(&s);return s.ticks;}
static unsigned expired(uint32_t now,uint32_t end){return (int32_t)(now-end)>=0;}
static uint32_t delay(unsigned ms){InterruptStats s;clockApi->stats(&s);return (ms/1000)*s.frequency+((ms%1000)*s.frequency+999)/1000+1;}
static int present(void){
    uint32_t prev=in32(0xcf8);int ok;
    out32(0xcf8,slot);ok=in32(0xcfc)==identity;
    if(ok){out32(0xcf8,slot+16);ok=in32(0xcfc)==bar;}
    if(ok){out32(0xcf8,slot+4);ok=(in16(0xcfc)&2)!=0;}
    out32(0xcf8,prev);return ok;
}
static int master(int enable){uint32_t prev=in32(0xcf8);int ok=1;
    out32(0xcf8,slot);
    if(in32(0xcfc)==identity){out32(0xcf8,slot+4);uint16_t c=in16(0xcfc);
        out16(0xcfc,(uint16_t)(enable?(c|4):(c&~4u)));ok=((in16(0xcfc)&4)!=0)==enable;
    }else ok=!enable;
    out32(0xcf8,prev);return ok;
}
// Wait for the controller's schedule-status acknowledgement before changing
// any descriptor reached by DMA. A failed acknowledgement revokes DMA.
static int waitreg(unsigned reg,uint32_t mask,uint32_t want,unsigned ms){
    uint32_t end=ticks()+delay(ms);
    for(unsigned n=0;n<2000000;++n){
        const uint32_t v=rd(reg);if(v==UINT32_MAX)return 0;
        if((v&mask)==want)return 1;
        if((n&255)==0&&expired(ticks(),end))return 0;
    }
    return 0;
}
static int quiesce(void){
    if(present()&&!fatal){
        wr(CMD,rd(CMD)&~(PSE|ASE));
        if(waitreg(STS,PSS|ASS,0,20)&&!(rd(STS)&(1u<<4)))return 1;
    }
    fatal=1;return master(0);
}
// PORTSC change bits are W1C; preserve other port controls, acknowledge
// only requested events. PE is cleared, never set by software.
static void port_write(unsigned reg,uint32_t set,uint32_t clear,uint32_t ack){
    uint32_t v=rd(reg);if(v==UINT32_MAX)return;
    wr(reg,((v&~CHANGES)&~clear)|set|(ack&CHANGES));
}
static uint32_t port_status(void* ctx,uint32_t p,UsbPortStatus* out){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;
    unsigned reg=PORT+4*(p-1);uint32_t v=rd(reg);PortReset* r=&resets[p-1];
    if(v==UINT32_MAX)return USB_DISCONNECTED;
    if(r->stage&&(!(v&CONNECT)||(v&OWNER)))r->stage=0;
    if(r->stage==1&&expired(ticks(),r->due)){
        port_write(reg,0,PORTRESET,0);r->stage=2;r->due=ticks()+delay(10);
    }
    if(r->stage==2&&expired(ticks(),r->due)){
        v=rd(reg);
        if(!(v&PORTRESET)){
            if((v&CONNECT)&&!(v&ENABLE)&&companion)port_write(reg,OWNER,0,CHANGES);
            r->stage=0;
        }else if(expired(ticks(),r->due+delay(100))){r->stage=0;return USB_TIMEOUT;}
    }
    v=rd(reg);*out=(UsbPortStatus){0};
    if(v&OWNER)return USB_OK; // companion HCD now owns this port
    if(v&CONNECT)out->flags|=USB_PORT_CONNECTED;
    if(v&ENABLE)out->flags|=USB_PORT_ENABLED;
    if(!powerControl||(v&POWER))out->flags|=USB_PORT_POWERED;
    if(v&SUSPEND)out->flags|=USB_PORT_SUSPENDED;
    if(v&OVERCURRENT)out->flags|=USB_PORT_OVERCURRENT;
    if(r->stage||(v&PORTRESET))out->flags|=USB_PORT_RESETTING;
    if(v&CSC)out->changes|=USB_PORT_CONNECTED;
    if(v&PEC)out->changes|=USB_PORT_ENABLED;
    if(v&OCC)out->changes|=USB_PORT_OVERCURRENT;
    // Only a successfully enabled EHCI port is confirmed high speed.
    // Before reset, K-state identifies low speed; other speed is tentative.
    if(v&CONNECT)out->speed=(v&ENABLE)?USB_HIGH:((v&(3u<<10))==(1u<<10)?USB_LOW:USB_HIGH);
    return USB_OK;
}
static int root_busy(unsigned p){for(unsigned i=0;i<DEVICE_SLOTS;++i)if(dev[i].used&&!dev[i].parent&&dev[i].root==p)return 1;return 0;}
static uint32_t configure_hub(void* c,uint32_t d,uint32_t count,uint32_t think,uint32_t multi){
    (void)c;(void)think;(void)multi;if(!d||d>DEVICE_SLOTS||!dev[d-1].used||!dev[d-1].address)return USB_INVALID;
    dev[d-1].hubPorts=count;return USB_OK;
}
static uint32_t port_command(void* ctx,uint32_t p,uint32_t cmd){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;
    unsigned reg=PORT+4*(p-1);uint32_t v=rd(reg);
    if(v&OWNER)return USB_NO_DEVICE;
    if(cmd==USB_PORT_CLEAR_CHANGE){port_write(reg,0,0,CHANGES);return USB_OK;}
    if(cmd==USB_PORT_DISABLE){if(job.active||resets[p-1].stage)return USB_BUSY;port_write(reg,0,ENABLE,CHANGES);return USB_OK;}
    if(cmd==USB_PORT_RESET){
        if(root_busy(p)||job.active||resets[p-1].stage||!expired(ticks(),powerDue))return USB_BUSY;
        if(!(v&CONNECT)||(powerControl&&!(v&POWER)))return USB_NO_DEVICE;
        if(companion&&(v&(3u<<10))==(1u<<10)){port_write(reg,OWNER,0,CHANGES);return USB_PENDING;}
        port_write(reg,PORTRESET,ENABLE,CHANGES);resets[p-1].stage=1;
        resets[p-1].due=ticks()+delay(50);return USB_PENDING;
    }
    if(cmd==USB_PORT_POWER_ON){if(powerControl){port_write(reg,POWER,0,0);powerDue=ticks()+delay(20);}return USB_OK;}
    if(root_busy(p)||job.active||resets[p-1].stage)return USB_BUSY;
    if(cmd==USB_PORT_POWER_OFF&&powerControl){port_write(reg,0,POWER,0);return USB_OK;}
    return USB_UNSUPPORTED;
}
static uint32_t open_device(void* ctx,const UsbDeviceConfig* c,uint32_t* out){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    if(c->speed!=USB_HIGH)return USB_UNSUPPORTED;
    unsigned p=c->port;
    if(c->parent){
        if(c->parent>DEVICE_SLOTS)return USB_INVALID;
        Device* parent=&dev[c->parent-1];
        if(!parent->used||!parent->address||!parent->hubPorts||p>parent->hubPorts)return USB_INVALID;
        p=parent->root;
    }else{
        if(!p||p>ports)return USB_INVALID;
        uint32_t v=rd(PORT+4*(p-1));
        if((v&(CONNECT|ENABLE|OWNER))!=(CONNECT|ENABLE)||resets[p-1].stage)return USB_NO_DEVICE;
        
        if(root_busy(p))return USB_BUSY;
    }
    unsigned freeSlot=DEVICE_SLOTS;
    for(unsigned i=0;i<DEVICE_SLOTS;++i){
        if(dev[i].used&&!dev[i].address)return USB_BUSY;
        if(!dev[i].used&&freeSlot==DEVICE_SLOTS)freeSlot=i;
        if(dev[i].used&&dev[i].parent==c->parent&&dev[i].port==c->port)return USB_BUSY;
    }
    if(freeSlot==DEVICE_SLOTS)return USB_NO_MEMORY;
    dev[freeSlot]=(Device){1,c->speed,0,c->maxPacket0,p,c->parent,c->port,0};*out=freeSlot+1;return USB_OK;
}
static uint32_t close_device(void* ctx,uint32_t d){(void)ctx;
    if(addressPending==d){if(!expired(ticks(),addressDue))return USB_BUSY;addressPending=0;}
    if(job.active)return USB_BUSY;dev[d-1]=(Device){0};return USB_OK;
}
static void packet(unsigned pid,unsigned n,unsigned toggle,const uint8_t* data){
    Endpoint* e=&ep[job.endpoint-1];Device* d=&dev[e->device-1];
    job.pid=pid;job.packetBytes=n;job.toggle=toggle;
    if(pid!=PID_IN)for(unsigned i=0;i<n;++i)bounce[i]=data[i];
    unsigned direction=pid==PID_SETUP?2:pid==PID_IN?1:0;
    memset(&td,0,sizeof td);memset(&qh,0,sizeof qh);
    td.next=td.alt=TERMINATE;
    td.token=(toggle?0x80000000u:0)|(n<<16)|(1u<<15)|(3u<<10)|(direction<<8)|ACTIVE;
    if(n)td.buffer[0]=(uint32_t)bounce;
    qh.characteristics=d->address|(e->number<<8)|(2u<<12)|(1u<<14)|(e->packet<<16);
    qh.capabilities=1u<<30; // one transaction per microframe
    qh.next=(uint32_t)&td;qh.alt=TERMINATE;
    wr(STS,0x3f);
    if(e->type!=USB_INTERRUPT){
        qh.link=(uint32_t)&qh|QH_LINK;qh.characteristics|=1u<<15;
        wr(ASYNC,(uint32_t)&qh);wr(CMD,RUN|ASE|(8u<<16));
    }else{
        unsigned micros=1u<<(e->interval-1),period=micros<8?1:micros/8;
        unsigned mask=0;for(unsigned u=0;u<8;u+=micros)mask|=1u<<u;
        qh.link=TERMINATE;qh.capabilities|=mask;
        for(unsigned i=0;i<1024;++i)frames[i]=(i&(period-1))?TERMINATE:((uint32_t)&qh|QH_LINK);
        wr(CMD,RUN|PSE|(8u<<16));
    }
}
static void next_packet(void);
static uint32_t start_job(uint32_t e,uint32_t ticket,const UsbTransfer* t,unsigned internal){
    if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    Endpoint* x=&ep[e-1];if(x->poison)return USB_STALL;
    if((rd(PORT+4*(dev[x->device-1].root-1))&(CONNECT|ENABLE|OWNER))!=(CONNECT|ENABLE))return USB_DISCONNECTED;
    if(t->bytes>MAX_TRANSFER||t->timeoutMs>60000)return USB_INVALID;
    if(!quiesce()||fatal)return USB_IO_ERROR;
    memset(&job,0,sizeof job);job.active=1;job.endpoint=e;job.ticket=ticket;job.internal=internal;job.transfer=*t;
    job.deadline=ticks()+delay(t->timeoutMs);job.stage=x->type==USB_CONTROL?0:1;job.toggle=x->toggle;
    next_packet();return USB_OK;
}
static void finish(uint32_t status){Endpoint* e=&ep[job.endpoint-1];
    if(status!=USB_OK&&e->type!=USB_CONTROL&&!(status==USB_TIMEOUT&&e->type==USB_INTERRUPT&&job.transfer.direction==USB_IN&&!job.actual))e->poison=1;
    job.status=status;job.finished=1;
}
static uint32_t advance(void){
    if(job.finished)return USB_OK;Endpoint* e=&ep[job.endpoint-1];
    if(!present()||(rd(PORT+4*(dev[e->device-1].root-1))&(CONNECT|ENABLE|OWNER))!=(CONNECT|ENABLE)){
        if(!quiesce())return USB_PENDING;finish(USB_DISCONNECTED);return USB_OK;}
    uint32_t token=td.token;
    if(token&ACTIVE){
        if(!(rd(STS)&(1u<<4))&&!expired(ticks(),job.deadline))return USB_PENDING;
        if(!quiesce())return USB_PENDING;if(td.token&ACTIVE){finish(fatal?USB_IO_ERROR:USB_TIMEOUT);return USB_OK;}
    }
    if(!quiesce())return USB_PENDING;
    if(fatal){finish(USB_IO_ERROR);return USB_OK;}
    token=td.token;
    if(token&0x7c){finish((token&TD_HALTED)&&!(token&0x3c)?USB_STALL:USB_IO_ERROR);return USB_OK;}
    unsigned remaining=(token>>16)&0x7fff;
    if(remaining>job.packetBytes||(job.pid!=PID_IN&&remaining)){finish(USB_IO_ERROR);return USB_OK;}
    unsigned actual=job.packetBytes-remaining;
    if(job.stage==0){job.stage=job.transfer.bytes?1:2;job.toggle=1;next_packet();return USB_PENDING;}
    if(job.stage==2){finish(USB_OK);return USB_OK;}
    if(job.pid==PID_IN)for(unsigned i=0;i<actual;++i)((uint8_t*)job.transfer.buffer)[job.actual+i]=bounce[i];
    job.actual+=actual;job.toggle^=1;if(e->type!=USB_CONTROL)e->toggle=job.toggle;
    if(job.actual==job.transfer.bytes||actual<job.packetBytes){if(e->type!=USB_CONTROL){finish(USB_OK);return USB_OK;}job.stage=2;}
    next_packet();return USB_PENDING;
}
#define USB_ENDPOINT_POLICY(c) if((c)->type==USB_INTERRUPT&&((c)->mult||(c)->interval>14))return USB_UNSUPPORTED;
#include "usb_legacy_packet.inc"
static uint32_t stop(void* ctx,uint32_t accessible){(void)ctx;
    if(accessible&&present()){wr(INTR,0);wr(CMD,0);waitreg(STS,HALTED,HALTED,20);}
    if(!master(0))return USB_BUSY;
    if(accessible&&present())wr(CONFIG,0);
    slot=0;controller=0;base=0;ports=0;fatal=0;addressPending=0;
    memset(dev,0,sizeof dev);memset(ep,0,sizeof ep);memset(resets,0,sizeof resets);memset(&job,0,sizeof job);return USB_OK;
}
static const UsbHcdOps ops={OS_USB_HOST_ABI,sizeof(UsbHcdOps),port_status,port_command,open_device,address_device,close_device,
    open_endpoint,close_endpoint,reset_endpoint,submit,cancel,result,stop,configure_hub};
// Traverse the bounded PCI extended capability chain, claim OS ownership,
// and disable legacy SMI only after the BIOS releases the semaphore.
static int handoff(unsigned offset){
    uint32_t prev=in32(0xcf8);int ok=1;unsigned visited=0;
    while(offset){
        if(offset<0x40||offset>0xfc||(offset&3)||++visited>48){ok=0;break;}
        out32(0xcf8,slot+offset);uint32_t v=in32(0xcfc);
        if((v&255)==1){
            if(offset>0xf8){ok=0;break;}
            out32(0xcfc,v|(1u<<24));v=in32(0xcfc);
            uint32_t end=ticks()+delay(1000);
            for(unsigned i=0;(v&(1u<<16))&&i<2000000;++i){
                v=in32(0xcfc);if((i&255)==0&&expired(ticks(),end))break;
            }
            if((v&(1u<<16))||!(v&(1u<<24))){ok=0;break;}
            out32(0xcf8,slot+offset+4);out32(0xcfc,0xffff0000u);
        }
        offset=(v>>8)&255;
    }
    out32(0xcf8,prev);return ok;
}
int driver_main(Devices* d){
    const UsbHostApi* api=devices_usb(d);
    if(!api||!d->mapMmio||!d->claimDma||!d->interrupts||!d->interrupts->stats||d->pciTarget>0xffffu||slot)return DRIVER_ERROR;
    uint32_t prev=in32(0xcf8);slot=0x80000000u|(d->pciTarget<<8);
    out32(0xcf8,slot);identity=in32(0xcfc);out32(0xcf8,slot+8);
    if(usb_pci_type(in32(0xcfc))!=USB_HC_EHCI){out32(0xcf8,prev);slot=0;return DRIVER_ABSENT;}
    out32(0xcf8,slot+16);bar=in32(0xcfc);out32(0xcf8,prev);
    capbase=bar&~15u;clockApi=d->interrupts;
    if((bar&15)||!capbase||(capbase&255)||!present()||!d->mapMmio(capbase&~4095u,4096)){slot=0;return DRIVER_ERROR;}
    uint32_t version=*(volatile uint32_t*)capbase, length=version&255;
    uint32_t hcs=*(volatile uint32_t*)(capbase+4),hcc=*(volatile uint32_t*)(capbase+8);
    ports=hcs&15;companion=(hcs>>12)&15;powerControl=(hcs>>4)&1;
    if((version>>16)<0x100||length<0x10||length>0x80||(length&3)||!ports||
       length+PORT+4*ports>256){slot=0;return DRIVER_ERROR;}
    base=capbase+length;
    if(!handoff((hcc>>8)&255)||!master(0)){slot=0;return DRIVER_ERROR;}
    wr(INTR,0);wr(CMD,0);
    if(!waitreg(STS,HALTED,HALTED,100)){stop(0,1);return DRIVER_ERROR;}
    wr(CMD,RESET);
    if(!waitreg(CMD,RESET,0,100)){stop(0,1);return DRIVER_ERROR;}
    if(((uint32_t)frames&4095)||((uint32_t)&qh&31)||((uint32_t)&td&31)||((uint32_t)bounce&4095)||
       !d->claimDma((uint32_t)frames,sizeof frames)||!d->claimDma((uint32_t)&qh,sizeof qh)||
       !d->claimDma((uint32_t)&td,sizeof td)||!d->claimDma((uint32_t)bounce,sizeof bounce)){stop(0,1);return DRIVER_ERROR;}
    for(unsigned i=0;i<1024;++i)frames[i]=TERMINATE;
    memset(&qh,0,sizeof qh);memset(&td,0,sizeof td);
    if(hcc&1)wr(SEGMENT,0);wr(FRINDEX,0);
    wr(PERIODIC,(uint32_t)frames);wr(ASYNC,(uint32_t)&qh);
    wr(STS,0x3f);
    UsbHostCaps caps={USB_HC_EHCI,ports,USB_HIGH,MAX_TRANSFER};
    if(api->bind(0x10000u|d->pciTarget,&caps,&ops,0,&controller)!=USB_OK){stop(0,1);return DRIVER_ERROR;}
    if(!master(1)){api->unbind(controller);return DRIVER_ERROR;}
    wr(CMD,RUN|(8u<<16));wr(CONFIG,1);
    if(powerControl)for(unsigned i=0;i<ports;++i)port_write(PORT+4*i,POWER,0,CHANGES);
    powerDue=ticks()+delay(20);return DRIVER_READY;
}
