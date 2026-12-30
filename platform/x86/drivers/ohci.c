// OHCI USB 1.x host controller. Independent resident driver, common USB API.
#include "core/devices.h"
#include "io.h"
#include <string.h>

enum { REV=0, CTRL=4, CMD=8, INTS=12, INTE=16, INTD=20, HCCA_REG=24,
       PERIOD_CURRENT=28, CONTROL_HEAD=32, CONTROL_CURRENT=36, BULK_HEAD=40,
       BULK_CURRENT=44, DONE_HEAD=48, FM_INTERVAL=52, FM_NUMBER=60,
       PERIOD_START=64, LS_THRESHOLD=68, RH_A=72, RH_B=76, RH_STATUS=80, RH_PORT=84 };
enum { PLE=4, CLE=16, BLE=32, OPERATIONAL=128, IR=256, HCR=1, CLF=2, BLF=4, OCR=8 };
enum { CONNECT=1, ENABLE=2, SUSPEND=4, OVERCURRENT=8, PORTRESET=16, POWER=256, LOWSPEED=512,
       CSC=1u<<16, PESC=1u<<17, PRSC=1u<<20, PORT_CHANGES=0x001f0000u };
enum { PID_SETUP=0x2d, PID_IN=0x69, PID_OUT=0xe1, MAX_PORTS=15, MAX_TRANSFER=4096, EP_SLOTS=128, DEVICE_SLOTS=127 };
typedef struct { volatile uint32_t table[32];volatile uint16_t frame,pad;volatile uint32_t done;uint8_t reserved[120]; } Hcca;
typedef struct { volatile uint32_t flags,tail,head,next; } Ed;
typedef struct { volatile uint32_t flags,cbp,next,be; } Td;
_Static_assert(sizeof(Hcca)==256 && sizeof(Ed)==16 && sizeof(Td)==16,"OHCI DMA layout");
__declspec(align(256)) static Hcca hcca;
__declspec(align(16)) static Ed ed;
__declspec(align(16)) static Td td,dummy;
__declspec(align(64)) static volatile uint8_t bounce[64];
typedef struct { unsigned used,speed,address,packet0,root,parent,port,hubPorts; } Device;
typedef struct { unsigned used,device,number,type,direction,packet,interval,toggle,poison; } Endpoint;
typedef struct { unsigned stage; uint32_t due; } PortReset;
static Device dev[DEVICE_SLOTS];static Endpoint ep[EP_SLOTS];static PortReset resets[MAX_PORTS];
static uint32_t slot,identity,bar,controller,ports,base,powerDue;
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
// Disable scheduling and observe a subsequent SOF before rewriting any ED/TD.
// The HCCA stays owned and DMA mapped until PCI bus mastering is revoked.
static int quiesce(void){
    if(present()&&!fatal){
        wr(CTRL,OPERATIONAL);uint32_t frame=rd(FM_NUMBER)&0xffff;
        for(unsigned i=0;i<200000;++i){uint32_t c=rd(CTRL),f=rd(FM_NUMBER);
            if(c==UINT32_MAX||f==UINT32_MAX)break;
            if(!(c&(PLE|CLE|BLE))&&(f&0xffff)!=frame){wr(CONTROL_CURRENT,0);wr(BULK_CURRENT,0);return 1;}
        }
    }
    fatal=1;return master(0);
}
static uint32_t port_status(void* ctx,uint32_t p,UsbPortStatus* out){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;
    unsigned reg=RH_PORT+4*(p-1);uint32_t v=rd(reg);PortReset* r=&resets[p-1];
    if(v==UINT32_MAX)return USB_DISCONNECTED;
    if(r->stage&&!(v&CONNECT))r->stage=0;
    if(r->stage==1){
        if(!(v&PORTRESET)&&(v&PRSC)){wr(reg,PORT_CHANGES);r->stage=2;r->due=ticks()+delay(10);}
        else if(expired(ticks(),r->due)){wr(reg,1);r->stage=0;return USB_TIMEOUT;}
    }
    if(r->stage==2&&expired(ticks(),r->due))r->stage=0;
    v=rd(reg);out->flags=0;out->changes=0;
    if(v&CONNECT)out->flags|=USB_PORT_CONNECTED;if(v&ENABLE)out->flags|=USB_PORT_ENABLED;
    if(v&POWER)out->flags|=USB_PORT_POWERED;if(v&SUSPEND)out->flags|=USB_PORT_SUSPENDED;
    if(v&OVERCURRENT)out->flags|=USB_PORT_OVERCURRENT;if(r->stage||v&PORTRESET)out->flags|=USB_PORT_RESETTING;
    if(v&CSC)out->changes|=USB_PORT_CONNECTED;if(v&PESC)out->changes|=USB_PORT_ENABLED;
    if(v&(1u<<18))out->changes|=USB_PORT_SUSPENDED;if(v&(1u<<19))out->changes|=USB_PORT_OVERCURRENT;
    if(v&PRSC)out->changes|=USB_PORT_RESETTING;out->speed=(v&CONNECT)?((v&LOWSPEED)?USB_LOW:USB_FULL):0;return USB_OK;
}
static int root_busy(unsigned p){for(unsigned i=0;i<DEVICE_SLOTS;++i)if(dev[i].used&&!dev[i].parent&&dev[i].root==p)return 1;return 0;}
static uint32_t configure_hub(void* c,uint32_t d,uint32_t count,uint32_t think,uint32_t multi){
    (void)c;(void)think;(void)multi;if(!d||d>DEVICE_SLOTS||!dev[d-1].used||!dev[d-1].address)return USB_INVALID;
    dev[d-1].hubPorts=count;return USB_OK;
}
static uint32_t port_command(void* ctx,uint32_t p,uint32_t cmd){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;
    unsigned reg=RH_PORT+4*(p-1);
    if(cmd==USB_PORT_CLEAR_CHANGE){wr(reg,PORT_CHANGES);return USB_OK;}
    if(cmd==USB_PORT_DISABLE){if(job.active||resets[p-1].stage)return USB_BUSY;wr(reg,CONNECT);return USB_OK;}
    if(cmd==USB_PORT_RESET){
        if(root_busy(p)||job.active||resets[p-1].stage||!expired(ticks(),powerDue))return USB_BUSY;
        uint32_t v=rd(reg);if(!(v&CONNECT)||!(v&POWER))return USB_NO_DEVICE;
        wr(reg,PORT_CHANGES);wr(reg,PORTRESET);resets[p-1].stage=1;resets[p-1].due=ticks()+delay(200);return USB_PENDING;
    }
    if(cmd==USB_PORT_POWER_ON){wr(reg,POWER);powerDue=ticks()+delay(2*((rd(RH_A)>>24)&255));return USB_OK;}
    if(root_busy(p)||job.active||resets[p-1].stage)return USB_BUSY;
    // Per-port switching only; ganged/no-power-switch hubs cannot power off a single port.
    if(cmd==USB_PORT_POWER_OFF){if(!(rd(RH_A)&(1u<<8))||(rd(RH_A)&(1u<<9)))return USB_UNSUPPORTED;wr(reg,LOWSPEED);return USB_OK;}
    return USB_UNSUPPORTED;
}
static uint32_t open_device(void* ctx,const UsbDeviceConfig* c,uint32_t* out){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    if(c->speed!=USB_LOW&&c->speed!=USB_FULL)return USB_UNSUPPORTED;
    unsigned p=c->port;
    if(c->parent){
        if(c->parent>DEVICE_SLOTS)return USB_INVALID;
        Device* parent=&dev[c->parent-1];
        if(!parent->used||!parent->address||!parent->hubPorts||p>parent->hubPorts)return USB_INVALID;
        p=parent->root;
    }else{
        if(!p||p>ports)return USB_INVALID;
        uint32_t v=rd(RH_PORT+4*(p-1));
        if((v&(CONNECT|ENABLE))!=(CONNECT|ENABLE)||resets[p-1].stage)return USB_NO_DEVICE;
        if(c->speed!=((v&LOWSPEED)?USB_LOW:USB_FULL))return USB_INVALID;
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
    // Explicit DATA0/DATA1 in the TD, ED direction from TD. One real TD and
    // a dummy tail; controller updates HeadP and places retired TD on DoneHead.
    unsigned direction=pid==PID_SETUP?0:pid==PID_OUT?1:2;
    td.flags=0xf0000000u|(direction<<19)|((toggle?3u:2u)<<24)|(pid==PID_IN?1u<<18:0);
    td.cbp=n?(uint32_t)bounce:0;td.be=n?(uint32_t)bounce+n-1:0;td.next=(uint32_t)&dummy;
    dummy.flags=0xf0000000u;dummy.cbp=dummy.next=dummy.be=0;
    ed.flags=d->address|(e->number<<7)|(d->speed==USB_LOW?1u<<13:0)|(e->packet<<16);
    ed.tail=(uint32_t)&dummy;ed.head=(uint32_t)&td;ed.next=0;
    hcca.done=0;wr(INTS,0x7f);
    if(e->type==USB_CONTROL){wr(CONTROL_HEAD,(uint32_t)&ed);wr(CONTROL_CURRENT,0);wr(CTRL,OPERATIONAL|CLE);wr(CMD,CLF);}
    else if(e->type==USB_BULK){wr(BULK_HEAD,(uint32_t)&ed);wr(BULK_CURRENT,0);wr(CTRL,OPERATIONAL|BLE);wr(CMD,BLF);}
    else {unsigned period=1;while(period<e->interval&&period<32)period<<=1;
        for(unsigned i=0;i<32;++i)hcca.table[i]=(i&(period-1))?0:(uint32_t)&ed;
        wr(CTRL,OPERATIONAL|PLE);}
}
static void next_packet(void);
static uint32_t start_job(uint32_t e,uint32_t ticket,const UsbTransfer* t,unsigned internal){
    if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    Endpoint* x=&ep[e-1];if(x->poison)return USB_STALL;
    if((rd(RH_PORT+4*(dev[x->device-1].root-1))&(CONNECT|ENABLE))!=(CONNECT|ENABLE))return USB_DISCONNECTED;
    if(t->bytes>MAX_TRANSFER||t->timeoutMs>60000)return USB_INVALID;
    // The OHCI periodic tree covers up to 32 frames; longer intervals need
    // additional software scheduling, not silently faster polling.
    if(x->type==USB_INTERRUPT&&x->interval>32)return USB_UNSUPPORTED;
    if(!quiesce()||fatal)return USB_IO_ERROR;
    memset(&job,0,sizeof job);job.active=1;job.endpoint=e;job.ticket=ticket;job.internal=internal;job.transfer=*t;
    job.deadline=ticks()+delay(t->timeoutMs);job.stage=x->type==USB_CONTROL?0:1;job.toggle=x->toggle;
    next_packet();return USB_OK;
}
static void finish(uint32_t status){Endpoint* e=&ep[job.endpoint-1];
    if(status!=USB_OK&&e->type!=USB_CONTROL&&!(status==USB_TIMEOUT&&e->type==USB_INTERRUPT&&job.transfer.direction==USB_IN&&!job.actual))e->poison=1;
    ed.flags|=1u<<14;job.status=status;job.finished=1;
}
static uint32_t advance(void){
    if(job.finished)return USB_OK;Endpoint* e=&ep[job.endpoint-1];
    if(!present()||!(rd(RH_PORT+4*(dev[e->device-1].root-1))&CONNECT)){
        if(!quiesce())return USB_PENDING;finish(USB_DISCONNECTED);return USB_OK;}
    unsigned cc=td.flags>>28;
    // ED head advancement (or halt) proves the TD retired, not merely a
    // transient condition code while the controller retries the packet.
    if(!(ed.head&1)&&((ed.head&~15u)!=(uint32_t)&dummy)){
        if(!expired(ticks(),job.deadline))return USB_PENDING;
        if(!quiesce())return USB_PENDING;if(!(ed.head&1)&&((ed.head&~15u)!=(uint32_t)&dummy)){finish(fatal?USB_IO_ERROR:USB_TIMEOUT);return USB_OK;}
    }
    if(!quiesce())return USB_PENDING;
    if(fatal){finish(USB_IO_ERROR);return USB_OK;}
    cc=td.flags>>28;
    if(cc&&!(cc==9&&job.pid==PID_IN)){finish(cc==4?USB_STALL:cc==5?USB_TIMEOUT:USB_IO_ERROR);return USB_OK;}
    unsigned actual=job.packetBytes;uint32_t cbp=td.cbp;
    if(cbp){if(cbp<(uint32_t)bounce||cbp>(uint32_t)bounce+actual){finish(USB_IO_ERROR);return USB_OK;}actual=cbp-(uint32_t)bounce;}
    if(job.pid!=PID_IN&&actual!=job.packetBytes){finish(USB_IO_ERROR);return USB_OK;}
    if(job.stage==0){job.stage=job.transfer.bytes?1:2;job.toggle=1;next_packet();return USB_PENDING;}
    if(job.stage==2){finish(USB_OK);return USB_OK;}
    if(job.pid==PID_IN)for(unsigned i=0;i<actual;++i)((uint8_t*)job.transfer.buffer)[job.actual+i]=bounce[i];
    job.actual+=actual;job.toggle^=1;if(e->type!=USB_CONTROL)e->toggle=job.toggle;
    if(job.actual==job.transfer.bytes||actual<job.packetBytes){if(e->type!=USB_CONTROL){finish(USB_OK);return USB_OK;}job.stage=2;}
    next_packet();return USB_PENDING;
}
#include "usb_legacy_packet.inc"
static uint32_t stop(void* ctx,uint32_t accessible){(void)ctx;
    if(accessible&&present()){wr(INTD,UINT32_MAX);wr(CTRL,0);}
    if(!master(0))return USB_BUSY;
    slot=0;controller=0;base=0;ports=0;fatal=0;addressPending=0;
    memset(dev,0,sizeof dev);memset(ep,0,sizeof ep);memset(resets,0,sizeof resets);memset(&job,0,sizeof job);return USB_OK;
}
static const UsbHcdOps ops={OS_USB_HOST_ABI,sizeof(UsbHcdOps),port_status,port_command,open_device,address_device,close_device,
    open_endpoint,close_endpoint,reset_endpoint,submit,cancel,result,stop,configure_hub};
int driver_main(Devices* d){
    const UsbHostApi* api=devices_usb(d);
    if(!api||!d->mapMmio||!d->claimDma||!d->interrupts||!d->interrupts->stats||d->pciTarget>0xffffu||slot)return DRIVER_ERROR;
    uint32_t prev=in32(0xcf8);slot=0x80000000u|(d->pciTarget<<8);
    out32(0xcf8,slot);identity=in32(0xcfc);out32(0xcf8,slot+8);
    if(usb_pci_type(in32(0xcfc))!=USB_HC_OHCI){out32(0xcf8,prev);slot=0;return DRIVER_ABSENT;}
    out32(0xcf8,slot+16);bar=in32(0xcfc);out32(0xcf8,prev);
    base=bar&~15u;clockApi=d->interrupts;
    if((bar&15)||!base||(base&255)||!present()||!d->mapMmio(base&~4095u,4096)){slot=0;return DRIVER_ERROR;}
    if((rd(REV)&255)!=0x10){slot=0;return DRIVER_ERROR;}
    // Firmware ownership handoff (interrupt routing bit) before reset.
    if(rd(CTRL)&IR){wr(CMD,OCR);unsigned n=200000;while((rd(CTRL)&IR)&&--n){}if(!n){slot=0;return DRIVER_ERROR;}}
    if(!master(0)){slot=0;return DRIVER_ERROR;}
    wr(INTD,UINT32_MAX);wr(CTRL,0);
    uint32_t fi=rd(FM_INTERVAL)&0x3fff;
    wr(CMD,HCR);unsigned wait=200000;while((rd(CMD)&HCR)&&--wait){}if(!wait){stop(0,1);return DRIVER_ERROR;}
    if(fi<210||fi>0x3fff){stop(0,1);return DRIVER_ERROR;}
    ports=rd(RH_A)&255;if(!ports||ports>MAX_PORTS){stop(0,1);return DRIVER_ERROR;}
    if(((uint32_t)&hcca&255)||((uint32_t)&ed&15)||((uint32_t)&td&15)||((uint32_t)&dummy&15)||
       !d->claimDma((uint32_t)&hcca,sizeof hcca)||!d->claimDma((uint32_t)&ed,sizeof ed)||
       !d->claimDma((uint32_t)&td,sizeof td)||!d->claimDma((uint32_t)&dummy,sizeof dummy)||
       !d->claimDma((uint32_t)bounce,sizeof bounce)){stop(0,1);return DRIVER_ERROR;}
    memset(&hcca,0,sizeof hcca);memset(&ed,0,sizeof ed);memset(&td,0,sizeof td);memset(&dummy,0,sizeof dummy);
    wr(HCCA_REG,(uint32_t)&hcca);wr(CONTROL_HEAD,0);wr(BULK_HEAD,0);wr(CONTROL_CURRENT,0);wr(BULK_CURRENT,0);
    wr(FM_INTERVAL,((rd(FM_INTERVAL)^0x80000000u)&0x80000000u)|(((fi-210)*6/7)<<16)|fi);
    wr(PERIOD_START,fi*9/10);wr(LS_THRESHOLD,0x628);wr(INTS,0x7f);
    UsbHostCaps caps={USB_HC_OHCI,ports,USB_LOW|USB_FULL,MAX_TRANSFER};
    if(api->bind(0x10000u|d->pciTarget,&caps,&ops,0,&controller)!=USB_OK){stop(0,1);return DRIVER_ERROR;}
    if(!master(1)){api->unbind(controller);return DRIVER_ERROR;}
    wr(CTRL,OPERATIONAL);wr(RH_STATUS,1u<<16);
    for(unsigned i=0;i<ports;++i)wr(RH_PORT+4*i,POWER);
    powerDue=ticks()+delay(2*((rd(RH_A)>>24)&255));return DRIVER_READY;
}
