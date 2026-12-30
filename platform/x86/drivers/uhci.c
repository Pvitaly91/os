// UHCI USB 1.x host controller: resident, polled, single transaction engine.
#include "core/devices.h"
#include "io.h"
#include <string.h>

enum { CMD=0, STS=2, INTR=4, FRNUM=6, FLBASE=8, SOF=12, PORTSC=16 };
enum { RUN=1, RESET=2, CONFIG=0x40, MAX64=0x80, HALTED=0x20 };
enum { CONNECT=1, CSC=2, ENABLE=4, PEC=8, LOWSPEED=0x100, PORTRESET=0x200, SUSPEND=0x1000 };
enum { ACTIVE=1u<<23, STALLED=1u<<22, BUFFERERR=1u<<21, BABBLE=1u<<20,
       NAK=1u<<19, CRC=1u<<18, BITSTUFF=1u<<17, LOW=1u<<26, RETRY=3u<<27 };
enum { PID_SETUP=0x2d, PID_IN=0x69, PID_OUT=0xe1, TERMINATE=1, QH_LINK=2 };
enum { MAX_PORTS=7, MAX_TRANSFER=4096, EP_SLOTS=128, DEVICE_SLOTS=127 };
typedef struct { volatile uint32_t link,status,token,buffer; } Td;
typedef struct { volatile uint32_t head,element,pad[2]; } Qh;
__declspec(align(4096)) static volatile uint32_t frames[1024];
__declspec(align(16)) static Qh queue;
__declspec(align(16)) static Td td;
__declspec(align(16)) static volatile uint8_t bounce[64];
typedef struct { unsigned used,speed,address,packet0,root,parent,port,hubPorts; } Device;
typedef struct { unsigned used,device,number,type,direction,packet,interval,toggle,poison; } Endpoint;
typedef struct { unsigned stage; uint32_t due; } PortReset;
static Device dev[DEVICE_SLOTS];
static Endpoint ep[EP_SLOTS];
static PortReset resets[MAX_PORTS];
static uint32_t slot,identity,bar,controller,ports;
static uint16_t base;
static const OsInterrupts* clockApi;
static unsigned fatal,framePeriod;
// Internal SET_ADDRESS has ticket zero; a user ticket is always nonzero.
static struct { unsigned active,finished,stage,packetBytes,pid,toggle,internal;
    uint32_t ticket,endpoint,deadline,actual,status;
    UsbTransfer transfer;
} job;
static unsigned addressPending;
static uint32_t addressDue;

static uint32_t in32(uint16_t p){uint32_t v;__asm {mov dx,p
    in eax,dx
    mov v,eax}return v;}
static void out32(uint16_t p,uint32_t v){__asm {mov dx,p
    mov eax,v
    out dx,eax}}
static uint16_t rd(unsigned reg){return in16((uint16_t)(base+reg));}
static void wr(unsigned reg,uint16_t v){out16((uint16_t)(base+reg),v);}
static uint32_t ticks(void){InterruptStats s;clockApi->stats(&s);return s.ticks;}
static unsigned expired(uint32_t now,uint32_t end){return (int32_t)(now-end)>=0;}
static uint32_t delay(unsigned ms){InterruptStats s;clockApi->stats(&s);
    // Round up plus one tick so the requested minimum is never shortened.
    return (ms/1000)*s.frequency+((ms%1000)*s.frequency+999)/1000+1;}
static int present(void){
    uint32_t prev=in32(0xcf8);int ok;
    out32(0xcf8,slot);ok=in32(0xcfc)==identity;
    if(ok){out32(0xcf8,slot+0x20);ok=in32(0xcfc)==bar;}
    if(ok){out32(0xcf8,slot+4);ok=(in16(0xcfc)&1)!=0;}
    out32(0xcf8,prev);return ok;
}
static int master(int enable){
    uint32_t prev=in32(0xcf8);int ok=1;
    out32(0xcf8,slot);
    if(in32(0xcfc)==identity){out32(0xcf8,slot+4);uint16_t cmd=in16(0xcfc);
        out16(0xcfc,(uint16_t)(enable?(cmd|4):(cmd&~4u)));ok=((in16(0xcfc)&4)!=0)==enable;
    }else ok=!enable;
    out32(0xcf8,prev);return ok;
}
static int halt(void){
    wr(INTR,0);wr(CMD,0);
    for(unsigned i=0;i<100000;++i){uint16_t status=rd(STS);if(status==0xffff)return 0;if(status&HALTED)return 1;}
    return 0;
}
static void run(void){wr(STS,0x1f);wr(CMD,RUN|CONFIG|MAX64);}
// No descriptor or bounce-buffer reuse until the UHCI has halted or PCI
// bus mastering has been positively revoked. On a failed halt, retire HCD.
static int quiesce(void){
    if(present()&&halt())return 1;
    fatal=1;return master(0);
}
static void portWrite(unsigned p,uint16_t set,uint16_t clear,uint16_t ack){
    unsigned r=PORTSC+2*(p-1);uint16_t v=rd(r);
    // Preserve only writable state, never accidentally acknowledge changes.
    v=(uint16_t)((v&(ENABLE|PORTRESET|SUSPEND|0x40))&~clear);
    wr(r,(uint16_t)(v|set|(ack&(CSC|PEC))));
}
static uint32_t port_status(void* ctx,uint32_t p,UsbPortStatus* out){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;
    PortReset* r=&resets[p-1];uint16_t v=rd(PORTSC+2*(p-1));
    if(r->stage&&!(v&CONNECT)){portWrite(p,0,PORTRESET|ENABLE,0);r->stage=0;}
    if(r->stage==1&&expired(ticks(),r->due)){portWrite(p,0,PORTRESET,0);r->stage=2;r->due=ticks()+delay(10);}
    if(r->stage==2&&expired(ticks(),r->due)){portWrite(p,ENABLE,0,CSC|PEC);r->stage=0;}
    v=rd(PORTSC+2*(p-1));out->flags=USB_PORT_POWERED;
    if(v&CONNECT)out->flags|=USB_PORT_CONNECTED;
    if(v&ENABLE)out->flags|=USB_PORT_ENABLED;
    if(r->stage)out->flags|=USB_PORT_RESETTING;
    if(v&SUSPEND)out->flags|=USB_PORT_SUSPENDED;
    out->changes=((v&CSC)?USB_PORT_CONNECTED:0)|((v&PEC)?USB_PORT_ENABLED:0);
    out->speed=(v&CONNECT)?((v&LOWSPEED)?USB_LOW:USB_FULL):0;return USB_OK;
}
static int root_busy(unsigned p){for(unsigned i=0;i<DEVICE_SLOTS;++i)if(dev[i].used&&!dev[i].parent&&dev[i].root==p)return 1;return 0;}
static uint32_t configure_hub(void* c,uint32_t d,uint32_t count,uint32_t think,uint32_t multi){
    (void)c;(void)think;(void)multi;if(!d||d>DEVICE_SLOTS||!dev[d-1].used||!dev[d-1].address)return USB_INVALID;
    dev[d-1].hubPorts=count;return USB_OK;
}
static uint32_t port_command(void* ctx,uint32_t p,uint32_t cmd){
    (void)ctx;if(fatal||!present())return USB_DISCONNECTED;
    if(cmd==USB_PORT_RESET){if(root_busy(p)||job.active||resets[p-1].stage)return USB_BUSY;
        if(!(rd(PORTSC+2*(p-1))&CONNECT))return USB_NO_DEVICE;
        portWrite(p,PORTRESET,ENABLE|SUSPEND,CSC|PEC);resets[p-1].stage=1;resets[p-1].due=ticks()+delay(50);return USB_PENDING;}
    if(cmd==USB_PORT_CLEAR_CHANGE){portWrite(p,0,0,CSC|PEC);return USB_OK;}
    if(cmd==USB_PORT_DISABLE){if(job.active||resets[p-1].stage)return USB_BUSY;portWrite(p,0,ENABLE,CSC|PEC);return USB_OK;}
    if(cmd==USB_PORT_POWER_ON)return USB_OK; // UHCI root ports are always powered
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
        uint32_t v=rd(PORTSC+2*(p-1));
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
    td.link=TERMINATE;td.token=pid|(d->address<<8)|(e->number<<15)|(toggle<<19)|((n?n-1:0x7ffu)<<21);
    td.buffer=n?(uint32_t)bounce:0;
    td.status=ACTIVE|RETRY|0x7ffu|(d->speed==USB_LOW?LOW:0);
    queue.element=(uint32_t)&td;run();
}
static void next_packet(void);
static uint32_t start_job(uint32_t e,uint32_t ticket,const UsbTransfer* t,unsigned internal){
    if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    Endpoint* x=&ep[e-1];Device* d=&dev[x->device-1];
    if(x->poison)return USB_STALL;
    if((rd(PORTSC+2*(dev[x->device-1].root-1))&(CONNECT|ENABLE))!=(CONNECT|ENABLE))return USB_DISCONNECTED;
    if(t->bytes>MAX_TRANSFER||t->timeoutMs>60000)return USB_INVALID;
    if(!quiesce()||fatal)return USB_IO_ERROR;
    // Run periodic endpoints only in eligible 1 ms frames. Round the
    // interval upward to a divisor of the 1024-entry hardware frame list.
    unsigned period=1;if(x->type==USB_INTERRUPT)while(period<x->interval)period<<=1;
    if(period!=framePeriod){for(unsigned i=0;i<1024;++i)frames[i]=(i&(period-1))?TERMINATE:((uint32_t)&queue|QH_LINK);framePeriod=period;}
    memset(&job,0,sizeof job);job.active=1;job.endpoint=e;job.ticket=ticket;job.internal=internal;job.transfer=*t;
    job.deadline=ticks()+delay(t->timeoutMs);job.stage=x->type==USB_CONTROL?0:1;job.toggle=x->toggle;
    (void)d;next_packet();return USB_OK;
}
static void finish(uint32_t status){
    Endpoint* e=&ep[job.endpoint-1];
    if(status!=USB_OK&&e->type!=USB_CONTROL&&!(status==USB_TIMEOUT&&e->type==USB_INTERRUPT&&job.transfer.direction==USB_IN&&!job.actual))e->poison=1;
    queue.element=TERMINATE;job.status=status;job.finished=1;
    if(!fatal&&present())run();
}
static uint32_t advance(void){
    if(job.finished)return USB_OK;
    Endpoint* e=&ep[job.endpoint-1];
    uint32_t status=td.status;
    if(!present()||!(rd(PORTSC+2*(dev[e->device-1].root-1))&CONNECT)){
        if(!quiesce())return USB_PENDING;finish(USB_DISCONNECTED);return USB_OK;}
    if(status&ACTIVE){if(!expired(ticks(),job.deadline))return USB_PENDING;
        if(!quiesce())return USB_PENDING;if(td.status&ACTIVE){finish(fatal?USB_IO_ERROR:USB_TIMEOUT);return USB_OK;}}
    if(!quiesce())return USB_PENDING;
    if(fatal){finish(USB_IO_ERROR);return USB_OK;}
    status=td.status;
    if(status&(STALLED|BUFFERERR|BABBLE|CRC|BITSTUFF|NAK)){
        finish(status&STALLED?USB_STALL:USB_IO_ERROR);return USB_OK;}
    unsigned actual=(status+1)&0x7ffu;
    if(actual>job.packetBytes||(job.pid!=PID_IN&&actual!=job.packetBytes)){finish(USB_IO_ERROR);return USB_OK;}
    if(job.stage==0){job.stage=job.transfer.bytes?1:2;job.toggle=1;next_packet();return USB_PENDING;}
    if(job.stage==2){finish(USB_OK);return USB_OK;}
    if(job.pid==PID_IN)for(unsigned i=0;i<actual;++i)((uint8_t*)job.transfer.buffer)[job.actual+i]=bounce[i];
    job.actual+=actual;job.toggle^=1;
    if(e->type!=USB_CONTROL)e->toggle=job.toggle;
    if(job.actual==job.transfer.bytes||actual<job.packetBytes){
        if(e->type!=USB_CONTROL){finish(USB_OK);return USB_OK;}
        job.stage=2;
    }
    next_packet();return USB_PENDING;
}
#include "usb_legacy_packet.inc"
static uint32_t stop(void* ctx,uint32_t accessible){(void)ctx;
    if(accessible&&present())halt();
    if(!master(0))return USB_BUSY;
    // DMA disabled even if the controller failed to halt or vanished.
    slot=0;controller=0;base=0;ports=0;fatal=0;addressPending=0;
    memset(dev,0,sizeof dev);memset(ep,0,sizeof ep);memset(resets,0,sizeof resets);memset(&job,0,sizeof job);return USB_OK;
}
static const UsbHcdOps ops={OS_USB_HOST_ABI,sizeof(UsbHcdOps),port_status,port_command,open_device,address_device,close_device,
    open_endpoint,close_endpoint,reset_endpoint,submit,cancel,result,stop,configure_hub};
int driver_main(Devices* d){
    const UsbHostApi* api=devices_usb(d);
    if(!api||!d->claimDma||!d->interrupts||!d->interrupts->stats||d->pciTarget>0xffffu||slot)return DRIVER_ERROR;
    uint32_t prev=in32(0xcf8);slot=0x80000000u|(d->pciTarget<<8);
    out32(0xcf8,slot);identity=in32(0xcfc);out32(0xcf8,slot+8);
    if(usb_pci_type(in32(0xcfc))!=USB_HC_UHCI){out32(0xcf8,prev);slot=0;return DRIVER_ABSENT;}
    out32(0xcf8,slot+0x20);bar=in32(0xcfc);out32(0xcf8,prev);
    if((bar&31)!=1||bar<0x1001||bar>0xffe1||!present()){slot=0;return DRIVER_ERROR;}
    base=(uint16_t)(bar&~31u);clockApi=d->interrupts;
    // Stop firmware bus mastering and legacy SMI before programming DMA.
    if(!master(0)){slot=0;return DRIVER_ERROR;}
    out32(0xcf8,slot+0xc0);out16(0xcfc,0x8f00);out32(0xcf8,prev);
    if(!halt()){stop(0,1);return DRIVER_ERROR;}
    wr(CMD,RESET);unsigned wait=100000;
    while((rd(CMD)&RESET)&&--wait){}if(!wait){stop(0,1);return DRIVER_ERROR;}
    for(ports=0;ports<MAX_PORTS;++ports){uint16_t v=rd(PORTSC+2*ports);if(v==0xffff||!(v&0x80))break;}
    if(!ports||!d->claimDma((uint32_t)frames,sizeof frames)||!d->claimDma((uint32_t)&queue,sizeof queue)||
       !d->claimDma((uint32_t)&td,sizeof td)||!d->claimDma((uint32_t)bounce,sizeof bounce)) {stop(0,1);return DRIVER_ERROR;}
    queue.head=queue.element=TERMINATE;td.link=TERMINATE;td.status=0;
    framePeriod=1;for(unsigned i=0;i<1024;++i)frames[i]=(uint32_t)&queue|QH_LINK;
    wr(INTR,0);wr(FRNUM,0);out32(base+FLBASE,(uint32_t)frames);out8(base+SOF,64);
    UsbHostCaps caps={USB_HC_UHCI,ports,USB_LOW|USB_FULL,MAX_TRANSFER};
    if(api->bind(0x10000u|d->pciTarget,&caps,&ops,0,&controller)!=USB_OK){stop(0,1);return DRIVER_ERROR;}
    if(!master(1)){api->unbind(controller);return DRIVER_ERROR;}
    run();return DRIVER_READY;
}
