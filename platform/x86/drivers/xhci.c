// xHCI root host, polled command/event rings, identity-mapped DMA.
// All callbacks execute on the serialized USB manager path.
#include "core/devices.h"
#include "io.h"
#include <string.h>
enum { SLOTS=8, RINGS=24, N=32, EVENTS=128, SCRATCH=16, MAX_TRANSFER=4096 };
enum { RUN=1, RESET=2, HALTED=1, CNR=2048, CONNECT=1, ENABLE=2, PR=16, POWER=512,
       WPR=0x80000000u, CHANGES=0x00fe0000u, PORT_RW=0x0e00c200u };
enum { CYCLE=1, CHAIN=16, IOC=32, IDT=64, ISP=4 };
typedef struct { volatile uint32_t lo,hi,status,ctrl; } Trb;
typedef struct { Trb t[N]; uint32_t index,cycle; uint8_t padding[504]; } Ring;
typedef struct { uint32_t lo,hi,size,reserved; } Erst;
_Static_assert(sizeof(Ring)==1024 && sizeof(Trb)==16,"xHCI ring layout");
__declspec(align(1024)) static Ring commands,transfers[RINGS];
__declspec(align(4096)) static Trb events[EVENTS];
__declspec(align(64)) static Erst erst;
__declspec(align(64)) static uint64_t dcbaa[SLOTS+1],scratchPointers[SCRATCH];
__declspec(align(4096)) static uint32_t output[SLOTS][512],input[33*16];
__declspec(align(4096)) static uint8_t scratch[SCRATCH][4096],bounce[MAX_TRANSFER];
typedef struct { unsigned used,port,speed,packet,ep0,parent,downstream,depth,route,hubPorts; } Device;
typedef struct { unsigned used,opened,slot,dci,type,dir,packet,poison; } Endpoint;
static Device devices[SLOTS+1];static Endpoint eps[RINGS];
static unsigned resetDue[256],protocol[256],slotType[256];
static uint32_t pci,identity,bar,cap,op,db,rt,ports,slots,words,power,host,consumer,eventCycle,fatal,dmaOff;
static const OsInterrupts* clockApi;
static int (*mapMmio)(uint32_t,uint32_t);
static struct {unsigned active,finished,ep,actual,status,shortSeen; uint32_t ticket,deadline,dataTrb,lastTrb; UsbTransfer t;} job;
static uint32_t in32(uint16_t p){uint32_t v;__asm {mov dx,p
    in eax,dx
    mov v,eax}return v;}
static void out32(uint16_t p,uint32_t v){__asm {mov dx,p
    mov eax,v
    out dx,eax}}
static uint32_t rd(uint32_t a){return *(volatile uint32_t*)a;}
static void wr(uint32_t a,uint32_t v){*(volatile uint32_t*)a=v;}
static void wr64(uint32_t a,uint32_t v){wr(a,v);wr(a+4,0);}
static uint32_t ticks(void){InterruptStats s;clockApi->stats(&s);return s.ticks;}
static uint32_t delay(unsigned ms){InterruptStats s;clockApi->stats(&s);return (ms/1000)*s.frequency+((ms%1000)*s.frequency+999)/1000+1;}
static int expired(uint32_t end){return (int32_t)(ticks()-end)>=0;}
static int present(void){uint32_t old=in32(0xcf8);int ok;
    out32(0xcf8,pci);ok=in32(0xcfc)==identity;
    if(ok){out32(0xcf8,pci+16);ok=in32(0xcfc)==bar;}
    if(ok&&(bar&4)){out32(0xcf8,pci+20);ok=in32(0xcfc)==0;}
    if(ok){out32(0xcf8,pci+4);ok=(in16(0xcfc)&2)!=0;}
    out32(0xcf8,old);return ok;
}
static int master(int enable){uint32_t old=in32(0xcf8);int ok;
    out32(0xcf8,pci);if(in32(0xcfc)==identity){out32(0xcf8,pci+4);
        uint16_t c=in16(0xcfc);out16(0xcfc,(uint16_t)(enable?c|4:c&~4u));ok=((in16(0xcfc)&4)!=0)==enable;
    }else ok=!enable;
    out32(0xcf8,old);if(ok)dmaOff=!enable;return ok;
}
static int fail(void){fatal=1;return master(0);}
static int waitreg(uint32_t a,uint32_t mask,uint32_t want,unsigned ms){
    uint32_t end=ticks()+delay(ms);
    for(unsigned i=0;i<2000000;++i){uint32_t v=rd(a);if(v==UINT32_MAX)return 0;
        if((v&mask)==want)return 1;if(!(i&255)&&expired(end))break;}return 0;
}
static int ensure(uint32_t offset,uint32_t len){
    if(!len||offset>UINT32_MAX-cap||len-1>UINT32_MAX-cap-offset)return 0;
    uint32_t a=(cap+offset)&~4095u,last=(cap+offset+len-1)&~4095u;
    return mapMmio(a,last-a+4096);
}
static void initring(Ring* r){memset(r,0,sizeof *r);r->cycle=1;
    r->t[N-1].lo=(uint32_t)r->t;r->t[N-1].ctrl=(6u<<10)|2;
}
static uint32_t push(Ring* r,uint32_t lo,uint32_t hi,uint32_t status,uint32_t ctrl,unsigned continuation){
    Trb* t=&r->t[r->index++];t->lo=lo;t->hi=hi;t->status=status;t->ctrl=ctrl|r->cycle;
    if(r->index==N-1){r->t[N-1].ctrl=(6u<<10)|2|r->cycle|(continuation?CHAIN:0);r->index=0;r->cycle^=1;}
    return (uint32_t)t;
}
static int event(Trb* e){
    Trb* p=&events[consumer];uint32_t ctrl=p->ctrl;if((ctrl&1)!=eventCycle)return 0;
    e->ctrl=ctrl;e->lo=p->lo;e->hi=p->hi;e->status=p->status;
    if(++consumer==EVENTS){consumer=0;eventCycle^=1;}
    wr64(rt+0x38,(uint32_t)&events[consumer]|8);return 1;
}
// Only one command in flight, and no other transfer while changing contexts.
static unsigned command(unsigned type,unsigned s,uint32_t parameter,uint32_t extra,unsigned* returned){
    if(fatal||!present())return 0;
    uint32_t ptr=push(&commands,parameter,0,0,(type<<10)|(s<<24)|extra,0);
    wr(db,0);uint32_t end=ticks()+delay(250);Trb e;
    for(unsigned i=0;i<2000000;++i){
        if(event(&e)){
            if(((e.ctrl>>10)&63)==33&&e.lo==ptr&&!e.hi){
                if(returned)*returned=e.ctrl>>24;return e.status>>24;
            }
        }
        if(!(i&255)&&expired(end))break;
    }
    fail();return 0;
}
static uint32_t portreg(unsigned p){return op+0x400+16*(p-1);}
static unsigned speedof(uint32_t v){switch((v>>10)&15){case 1:return USB_FULL;case 2:return USB_LOW;case 3:return USB_HIGH;case 4:return USB_SUPER;case 5:return USB_SUPER_PLUS;default:return 0;}}
static void portwrite(unsigned p,uint32_t bits){uint32_t a=portreg(p);wr(a,(rd(a)&PORT_RW)|bits);}
static uint32_t port_status(void* c,uint32_t p,UsbPortStatus* o){(void)c;
    if(fatal||!present())return USB_DISCONNECTED;
    if(!job.active){Trb ev;for(unsigned n=0;n<EVENTS&&event(&ev);++n){}}
    uint32_t v=rd(portreg(p));if(v==UINT32_MAX)return USB_DISCONNECTED;
    if(resetDue[p]){
        if(!(v&CONNECT)||(!(v&(PR|WPR))&&(v&ENABLE))){resetDue[p]=0;portwrite(p,v&CHANGES);v=rd(portreg(p));}
        else if(expired(resetDue[p])){resetDue[p]=0;return USB_TIMEOUT;}
    }
    *o=(UsbPortStatus){0};if(v&CONNECT){o->flags|=USB_PORT_CONNECTED;o->speed=speedof(v);}
    if(v&ENABLE)o->flags|=USB_PORT_ENABLED;if(!power||(v&POWER))o->flags|=USB_PORT_POWERED;
    if(v&8)o->flags|=USB_PORT_OVERCURRENT;if(((v>>5)&15)==3)o->flags|=USB_PORT_SUSPENDED;
    if(resetDue[p]||(v&(PR|WPR)))o->flags|=USB_PORT_RESETTING;
    if(v&(1u<<17))o->changes|=USB_PORT_CONNECTED;if(v&(1u<<18))o->changes|=USB_PORT_ENABLED;
    if(v&(1u<<20))o->changes|=USB_PORT_OVERCURRENT;return USB_OK;
}
static uint32_t port_command(void* c,uint32_t p,uint32_t cmd){(void)c;
    if(fatal||!present())return USB_DISCONNECTED;
    uint32_t v=rd(portreg(p));if(cmd==USB_PORT_CLEAR_CHANGE){portwrite(p,v&CHANGES);return USB_OK;}
    if(job.active)return USB_BUSY;
    for(unsigned s=1;s<=slots;++s)if(devices[s].used&&!devices[s].parent&&devices[s].port==p)return USB_BUSY;
    if(cmd==USB_PORT_RESET){if(!(v&CONNECT))return USB_NO_DEVICE;if(resetDue[p])return USB_BUSY;
        if(v&ENABLE){portwrite(p,v&CHANGES);return USB_OK;}
        portwrite(p,(protocol[p]>=3?WPR:PR)|(v&CHANGES));resetDue[p]=ticks()+delay(250);return USB_PENDING;}
    if(cmd==USB_PORT_POWER_ON&&power){portwrite(p,POWER);return USB_OK;}
    if(cmd==USB_PORT_POWER_OFF&&power){wr(portreg(p),v&(PORT_RW&~POWER));return USB_OK;}
    return USB_UNSUPPORTED;
}
static uint32_t* inctx(unsigned i){return input+i*words;}
static uint32_t* outctx(unsigned s,unsigned i){return output[s-1]+i*words;}
static unsigned alloc_ep(unsigned s,unsigned dci){for(unsigned i=0;i<RINGS;++i)if(!eps[i].used){
    eps[i]=(Endpoint){1,0,s,dci,0,0,0,0};initring(&transfers[i]);return i+1;}return 0;}
static void epctx(unsigned i,unsigned type,unsigned packet,unsigned interval,unsigned burst){
    Endpoint* e=&eps[i-1];uint32_t* p=inctx(e->dci+1);
    p[0]=interval<<16;p[1]=(3u<<1)|(type<<3)|(burst<<8)|(packet<<16);
    p[2]=(uint32_t)transfers[i-1].t|1;p[3]=0;p[4]=(packet?packet:8)|((type==3||type==7?packet*(burst+1):0)<<16);
}
static int safe(void){return fatal&& (dmaOff||master(0));}
static uint32_t open_device(void* c,const UsbDeviceConfig* d,uint32_t* out){(void)c;
    if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    unsigned root=d->port,route=0,depth=0,ttSlot=0,ttPort=0,ttMulti=0,speedId=0;
    if(d->parent){
        if(d->parent>slots||!devices[d->parent].used)return USB_INVALID;
        Device* h=&devices[d->parent];if(!h->hubPorts||d->port>h->hubPorts||h->depth>=5)return USB_UNSUPPORTED;
        root=h->port;depth=h->depth+1;route=h->route|((d->port>15?15:d->port)<<(4*h->depth));
        switch(d->speed){case USB_FULL:speedId=1;break;case USB_LOW:speedId=2;break;case USB_HIGH:speedId=3;break;case USB_SUPER:speedId=4;break;case USB_SUPER_PLUS:speedId=5;break;default:return USB_INVALID;}
        if(d->speed<USB_HIGH){
            // The TT is the nearest upstream high-speed hub and its downstream port.
            unsigned ancestor=d->parent,down=d->port;
            while(ancestor){Device* x=&devices[ancestor];
                if(x->speed==USB_HIGH){ttSlot=ancestor;ttPort=down;ttMulti=(outctx(ancestor,0)[0]>>25)&1;break;}
                down=x->downstream;ancestor=x->parent;
            }
        }
    }else{
        uint32_t v=rd(portreg(root));if((v&(CONNECT|ENABLE))!=(CONNECT|ENABLE)||speedof(v)!=d->speed)return USB_NO_DEVICE;
        speedId=(v>>10)&15;
    }
    unsigned s=0;if(command(9,0,0,slotType[root]<<16,&s)!=1||!s||s>slots)return USB_IO_ERROR;
    unsigned i=alloc_ep(s,1);if(!i){if(command(10,s,0,0,0)!=1)fail();return USB_NO_MEMORY;}
    devices[s]=(Device){1,root,d->speed,d->maxPacket0,i,d->parent,d->port,depth,route,0};eps[i-1].packet=d->maxPacket0;
    memset(output[s-1],0,sizeof output[0]);dcbaa[s]=(uint32_t)output[s-1];
    memset(input,0,sizeof input);input[1]=3;uint32_t* p=inctx(1);
    p[0]=route|(speedId<<20)|(ttMulti<<25)|(1u<<27);p[1]=root<<16;p[2]=ttSlot|(ttPort<<8);
    epctx(i,4,d->maxPacket0,0,0);
    if(command(11,s,(uint32_t)input,0,0)!=1){
        if(command(10,s,0,0,0)==1||safe()){dcbaa[s]=0;eps[i-1]=(Endpoint){0};devices[s]=(Device){0};}
        else fail();return USB_IO_ERROR;}
    *out=s;return USB_OK;
}
static uint32_t address_device(void* c,uint32_t s){(void)c;return devices[s].used&&!fatal?USB_OK:USB_DISCONNECTED;}
static uint32_t close_device(void* c,uint32_t s){(void)c;if(job.active)return USB_BUSY;
    if(!safe()&&command(10,s,0,0,0)!=1){if(!fail())return USB_BUSY;}
    for(unsigned i=0;i<RINGS;++i)if(eps[i].used&&eps[i].slot==s)eps[i]=(Endpoint){0};
    dcbaa[s]=0;devices[s]=(Device){0};return USB_OK;
}
static unsigned highest(unsigned s,unsigned exclude){unsigned n=1;
    for(unsigned i=0;i<RINGS;++i)if(i+1!=exclude&&eps[i].used&&eps[i].slot==s&&eps[i].dci>n)n=eps[i].dci;return n;
}
static void slotctx(unsigned s,unsigned n){memcpy(inctx(1),outctx(s,0),words*4);inctx(1)[0]=(inctx(1)[0]&0x07ffffffu)|(n<<27);}
static uint32_t configure_hub(void* c,uint32_t s,uint32_t count,uint32_t think,uint32_t multi){(void)c;
    if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    memset(input,0,sizeof input);input[1]=1;slotctx(s,highest(s,0));
    uint32_t* p=inctx(1);p[0]|=1u<<26;p[1]=(p[1]&0x00ffffffu)|(count<<24);
    if(devices[s].speed==USB_HIGH){p[0]=(p[0]&~(1u<<25))|(multi<<25);p[2]=(p[2]&~(3u<<16))|(think<<16);}
    if(command(12,s,(uint32_t)input,0,0)!=1)return USB_IO_ERROR;
    devices[s].hubPorts=count;return USB_OK;
}
static uint32_t open_endpoint(void* c,uint32_t s,const UsbEndpointConfig* e,uint32_t* out){(void)c;
    if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    Device* d=&devices[s];if(!e->number){unsigned i=d->ep0;Endpoint* x=&eps[i-1];
        if(x->opened)return USB_BUSY;
        if(e->maxPacket!=d->packet){memset(input,0,sizeof input);input[1]=2;memcpy(inctx(2),outctx(s,1),words*4);
            inctx(2)[1]=(inctx(2)[1]&65535)|(e->maxPacket<<16);
            if(command(13,s,(uint32_t)input,0,0)!=1)return USB_IO_ERROR;
            d->packet=x->packet=e->maxPacket;}
        x->opened=1;*out=i;return USB_OK;
    }
    if(e->mult||e->type==USB_ISOCHRONOUS)return USB_UNSUPPORTED;
    unsigned dci=2*e->number+e->direction,i=alloc_ep(s,dci);if(!i)return USB_NO_MEMORY;
    Endpoint* x=&eps[i-1];x->type=e->type;x->dir=e->direction;x->packet=e->maxPacket;
    unsigned interval=0;if(e->type==USB_INTERRUPT){
        if(d->speed>=USB_HIGH){if(e->interval>16){*x=(Endpoint){0};return USB_INVALID;}interval=e->interval-1;}
        else {unsigned v=e->interval*8;while(v>1){++interval;v>>=1;}if(interval>10)interval=10;}
    }
    memset(input,0,sizeof input);input[1]=1|(1u<<dci);slotctx(s,highest(s,0));
    epctx(i,(e->type==USB_BULK?2:3)+(e->direction?4:0),e->maxPacket,interval,e->maxBurst);
    if(command(12,s,(uint32_t)input,0,0)!=1){if(!fatal||safe())*x=(Endpoint){0};return USB_IO_ERROR;}
    x->opened=1;*out=i;return USB_OK;
}
static uint32_t close_endpoint(void* c,uint32_t i){(void)c;Endpoint* e=&eps[i-1];if(job.active)return USB_BUSY;
    if(e->dci==1){e->opened=0;return USB_OK;}
    if(!safe()){memset(input,0,sizeof input);input[0]=1u<<e->dci;input[1]=1;slotctx(e->slot,highest(e->slot,i));
        if(command(12,e->slot,(uint32_t)input,0,0)!=1&&!fail())return USB_BUSY;}
    *e=(Endpoint){0};return USB_OK;
}
static int requeue(unsigned i){Endpoint* e=&eps[i-1];Ring* r=&transfers[i-1];unsigned state=outctx(e->slot,e->dci)[0]&7;
    if(state==2){if(command(14,e->slot,0,e->dci<<16,0)!=1)return fail();}
    else if(state==1){if(command(15,e->slot,0,e->dci<<16,0)!=1)return fail();}
    else if(state!=3)return fail();
    if(command(16,e->slot,(uint32_t)&r->t[r->index]|r->cycle,e->dci<<16,0)!=1)return fail();
    return 1;
}
static uint32_t reset_endpoint(void* c,uint32_t i){(void)c;if(job.active)return USB_BUSY;
    if(fatal||!present())return USB_DISCONNECTED;if(!requeue(i)||fatal)return USB_IO_ERROR;eps[i-1].poison=0;return USB_OK;}
static uint32_t submit(void* c,uint32_t i,uint32_t ticket,const UsbTransfer* t){(void)c;
    if(fatal||!present())return USB_DISCONNECTED;if(job.active)return USB_BUSY;
    Endpoint* e=&eps[i-1];if(e->poison)return USB_STALL;
    if((rd(portreg(devices[e->slot].port))&(CONNECT|ENABLE))!=(CONNECT|ENABLE))return USB_DISCONNECTED;
    if(t->bytes>MAX_TRANSFER||t->timeoutMs>60000)return USB_INVALID;
    memset(&job,0,sizeof job);job.active=1;job.ep=i;job.ticket=ticket;job.t=*t;job.deadline=ticks()+delay(t->timeoutMs);
    if(t->direction==USB_OUT&&t->bytes)memcpy(bounce,t->buffer,t->bytes);
    Ring* r=&transfers[i-1];
    if(e->dci==1){
        uint32_t lo=0,hi=0;for(unsigned n=0;n<4;++n){lo|=(uint32_t)t->setup[n]<<(8*n);hi|=(uint32_t)t->setup[n+4]<<(8*n);}
        push(r,lo,hi,8,(2u<<10)|IDT|(t->bytes?(t->direction==USB_IN?3u:2u)<<16:0),1);
        if(t->bytes)job.dataTrb=push(r,(uint32_t)bounce,0,t->bytes,(3u<<10)|(t->direction==USB_IN?(1u<<16)|ISP:0),1);
        job.lastTrb=push(r,0,0,0,(4u<<10)|IOC|((!t->bytes||t->direction==USB_OUT)?1u<<16:0),0);
    }else job.dataTrb=job.lastTrb=push(r,(uint32_t)bounce,0,t->bytes,(1u<<10)|IOC|(t->direction==USB_IN?ISP:0),0);
    wr(db+4*e->slot,e->dci);return USB_OK;
}
static void finish(unsigned status){job.status=status;job.finished=1;if(status!=USB_OK&&!(status==USB_TIMEOUT&&eps[job.ep-1].type==USB_INTERRUPT&&job.t.direction==USB_IN))eps[job.ep-1].poison=1;}
static int abort_job(unsigned status){if(!present()){if(!fail())return 0;}
    else if(!safe()&&!requeue(job.ep))return 0;finish(status);return 1;}
static uint32_t cancel(void* c,uint32_t t){(void)c;if(!job.active||job.ticket!=t)return USB_INVALID;
    return job.finished||abort_job(USB_CANCELLED)?USB_OK:USB_BUSY;}
static uint32_t result(void* c,uint32_t t,UsbCompletion* o){(void)c;if(!job.active||job.ticket!=t)return USB_INVALID;
    Endpoint* e=&eps[job.ep-1];if(!job.finished){
        if(!present()||(rd(portreg(devices[e->slot].port))&(CONNECT|ENABLE))!=(CONNECT|ENABLE)){if(!abort_job(USB_DISCONNECTED))return USB_PENDING;}
        else {Trb ev;for(unsigned n=0;n<EVENTS&&event(&ev);++n){
            if(((ev.ctrl>>10)&63)!=32||(ev.ctrl>>24)!=e->slot||((ev.ctrl>>16)&31)!=e->dci)continue;
            unsigned cc=ev.status>>24,remain=ev.status&0xffffff;
            if(cc!=1&&cc!=13){if(!requeue(job.ep))return USB_PENDING;finish(cc==6?USB_STALL:USB_IO_ERROR);break;}
            if(ev.lo==job.dataTrb){if(remain>job.t.bytes){if(!abort_job(USB_IO_ERROR))return USB_PENDING;break;}job.actual=job.t.bytes-remain;job.shortSeen=1;}
            if(ev.lo==job.lastTrb){if(e->dci==1&&!job.shortSeen&&job.t.bytes)job.actual=job.t.bytes;finish(USB_OK);break;}
        }}
        if(!job.finished&&expired(job.deadline)&&!abort_job(USB_TIMEOUT))return USB_PENDING;
    }
    if(!job.finished)return USB_PENDING;
    if(job.status==USB_OK&&job.t.direction==USB_IN&&job.actual)memcpy(job.t.buffer,bounce,job.actual);
    *o=(UsbCompletion){job.status,job.status==USB_OK?job.actual:0};job.active=0;return USB_OK;
}
static uint32_t stop(void* c,uint32_t accessible){(void)c;
    if(accessible&&present()&&op){wr(op,0);waitreg(op+4,HALTED,HALTED,100);}
    if(!master(0))return USB_BUSY;pci=host=op=0;fatal=0;
    memset(devices,0,sizeof devices);memset(eps,0,sizeof eps);memset(&job,0,sizeof job);return USB_OK;
}
static const UsbHcdOps ops={OS_USB_HOST_ABI,sizeof(UsbHcdOps),port_status,port_command,open_device,address_device,close_device,open_endpoint,close_endpoint,reset_endpoint,submit,cancel,result,stop,configure_hub};
static int extensions(unsigned off){
    memset(protocol,0,sizeof protocol);memset(slotType,0,sizeof slotType);
    for(unsigned n=0;off&&n<256;++n){
        if(!ensure(off,4))return 0;uint32_t v=rd(cap+off),next=(v>>8)&255;
        if((v&255)==1){if(!ensure(off,8))return 0;wr(cap+off,v|(1u<<24));
            if(!waitreg(cap+off,(1u<<16)|(1u<<24),1u<<24,1000))return 0;wr(cap+off+4,0xffff0000u);}
        if((v&255)==2){if(!ensure(off,16))return 0;uint32_t p=rd(cap+off+8),st=rd(cap+off+12)&31;
            unsigned first=p&255,count=(p>>8)&255;
            if(!first||first+count>ports+1)return 0;
            for(unsigned i=first;i<first+count;++i){protocol[i]=v>>24;slotType[i]=st;}}
        if(!next)return 1;if(off>UINT32_MAX-next*4)return 0;off+=next*4;
    }return !off;
}
int driver_main(Devices* d){
    const UsbHostApi* api=devices_usb(d);if(!api||!d->mapMmio||!d->claimDma||!d->interrupts||!d->interrupts->stats||d->pciTarget>0xffffu||pci)return DRIVER_ERROR;
    uint32_t old=in32(0xcf8);pci=0x80000000u|(d->pciTarget<<8);out32(0xcf8,pci);identity=in32(0xcfc);out32(0xcf8,pci+8);
    if(usb_pci_type(in32(0xcfc))!=USB_HC_XHCI){out32(0xcf8,old);pci=0;return DRIVER_ABSENT;}
    out32(0xcf8,pci+16);bar=in32(0xcfc);out32(0xcf8,old);cap=bar&~15u;clockApi=d->interrupts;mapMmio=d->mapMmio;
    if(!cap||((bar&15)!=0&&(bar&15)!=4)||!present()||!ensure(0,32))goto error;
    uint32_t version=rd(cap),len=version&255,hcs=rd(cap+4),hcs2=rd(cap+8),hcc=rd(cap+16);
    unsigned scratchCount=((hcs2>>27)&31)|(((hcs2>>21)&31)<<5);
    ports=hcs>>24;slots=hcs&255;if(slots>SLOTS)slots=SLOTS;words=(hcc&4)?16:8;power=hcc&8;
    uint32_t dboff=rd(cap+20)&~3u,rtoff=rd(cap+24)&~31u;
    if((version>>16)<0x100||len<32||(len&3)||!ports||!slots||scratchCount>SCRATCH||
       !ensure(len,0x400+16*ports)||!ensure(dboff,4*(slots+1))||!ensure(rtoff,0x40))goto error;
    op=cap+len;db=cap+dboff;rt=cap+rtoff;
    if(!extensions((hcc>>16)*4)||!master(0))goto error;
    wr(op,0);if(!waitreg(op+4,HALTED,HALTED,100))goto error;
    wr(op,RESET);if(!waitreg(op,RESET,0,100)||!waitreg(op+4,CNR,0,100)||!(rd(op+8)&1))goto error;
#define CLAIM(x) if(!d->claimDma((uint32_t)&(x),sizeof(x)))goto error
    CLAIM(commands);CLAIM(transfers);CLAIM(events);CLAIM(erst);CLAIM(dcbaa);CLAIM(output);CLAIM(input);CLAIM(scratchPointers);CLAIM(scratch);CLAIM(bounce);
#undef CLAIM
    initring(&commands);memset(events,0,sizeof events);memset(dcbaa,0,sizeof dcbaa);memset(resetDue,0,sizeof resetDue);
    consumer=0;eventCycle=1;fatal=0;
    for(unsigned i=0;i<scratchCount;++i)scratchPointers[i]=(uint32_t)scratch[i];if(scratchCount)dcbaa[0]=(uint32_t)scratchPointers;
    UsbHostCaps caps={USB_HC_XHCI,ports,USB_LOW|USB_FULL|USB_HIGH|USB_SUPER|USB_SUPER_PLUS,MAX_TRANSFER};
    if(api->bind(0x10000u|d->pciTarget,&caps,&ops,0,&host)!=USB_OK)goto error;
    if(!master(1)){api->unbind(host);return DRIVER_ERROR;}
    erst=(Erst){(uint32_t)events,0,EVENTS,0};wr64(op+0x30,(uint32_t)dcbaa);wr64(op+0x18,(uint32_t)commands.t|1);
    wr(op+0x38,slots);wr(rt+0x20,1);wr(rt+0x24,0);wr(rt+0x28,1);
    wr64(rt+0x30,(uint32_t)&erst);wr64(rt+0x38,(uint32_t)events);
    wr(op,RUN);if(!waitreg(op+4,HALTED,0,100)){api->unbind(host);return DRIVER_ERROR;}
    if(power)for(unsigned p=1;p<=ports;++p)portwrite(p,POWER);
    return DRIVER_READY;
error: stop(0,0);return DRIVER_ERROR;
}
