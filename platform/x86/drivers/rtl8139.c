#include "core/devices.h"
#include "io.h"

// Conventional RTL8139 (not C+), exact enumerated PCI function, port BAR.
// No guest NIC is attached in the standard profile. No link-layer frames are
// emitted at initialisation. Buffers are private to this resident image.
static uint16_t port;
static uint32_t pciSlot;
static uint32_t read32(uint16_t p) {
    uint32_t value;
    __asm {
        mov dx,p
        in eax,dx
        mov value,eax
    }
    return value;
}
static void write32(uint16_t p,uint32_t value) {
    __asm {
        mov dx,p
        mov eax,value
        out dx,eax
    }
}
enum { Ring=8192, Frame=1514 };
__declspec(align(256)) static volatile uint8_t receiveRing[Ring+16+2048];
__declspec(align(16)) static volatile uint8_t transmitBuffer[Frame];
static unsigned head;
static int busy;
static int present(void) {
    if (!pciSlot) return 0;
    uint32_t previous=read32(0xcf8);
    write32(0xcf8,pciSlot);
    int same=read32(0xcfc)==0x813910ec;
    if(same){
        write32(0xcf8,pciSlot+0x10);
        same=read32(0xcfc)==((uint32_t)port|1u);
        if(same){write32(0xcf8,pciSlot+4);same=(in16(0xcfc)&1)!=0;}
    }
    write32(0xcf8,previous);
    return same;
}
static int link(void) { return present() && !(in8(port+0x58)&4); }
static int send_frame(const uint8_t* data,unsigned n) {
    if (!data || n<14 || n>Frame || !link()) return -1;
    if (busy && !(read32(port+0x10)&0x2000)) return 0;
    for (unsigned i=0;i<n;++i) transmitBuffer[i]=data[i];
    while (n<60) transmitBuffer[n++]=0;
    write32(port+0x10,n); // descriptor 0, queued asynchronously
    busy=1;
    return 1;
}
static int receive_frame(uint8_t* data,unsigned capacity) {
    if (!data || capacity<Frame || !present()) return -1;
    if (in8(port+0x37)&1) return 0;
    const volatile uint8_t* p=receiveRing+head;
    unsigned count=p[2]|(p[3]<<8);
    if (count==0xfff0) return 0;
    if (count<18 || count>Frame+4) return -1;
    int ok=(p[0]&0x3f)==1;
    if (ok) for (unsigned i=0;i<count-4;++i) data[i]=p[4+i];
    head=(head+4+count+3)&(Ring-4);
    out16(port+0x38,(uint16_t)(head-16));
    out16(port+0x3e,3);
    return ok ? (int)count-4 : -1;
}
static void stop_network(void) {
    if (!pciSlot) return;
    // Surprise removal: do not touch an unowned I/O BAR. If the same
    // function still exists, disable bus mastering before releasing memory.
    uint32_t previous=read32(0xcf8);
    if(present()){out16(port+0x3c,0);out8(port+0x37,0);}
    write32(0xcf8,pciSlot);
    if(read32(0xcfc)==0x813910ec){
        write32(0xcf8,pciSlot+4);
        out16(0xcfc,(uint16_t)(in16(0xcfc)&~4u));
    }
    write32(0xcf8,previous);
    pciSlot=0;port=0;head=0;busy=0;
}
int driver_main(Devices* d) {
    if (!accepts_devices(d)) return DRIVER_ERROR;
    if(d->pciTarget>0xffffu || pciSlot)return DRIVER_ERROR;
    const uint32_t previous=read32(0xcf8);
    const uint32_t slot=0x80000000u|(d->pciTarget<<8);
    write32(0xcf8,slot);
    if(read32(0xcfc)!=0x813910ec){write32(0xcf8,previous);return DRIVER_ABSENT;}
    write32(0xcf8,slot+0x10);
    uint32_t bar=read32(0xcfc);
    if (!(bar&1) || bar<0x1001 || bar>0xff01){write32(0xcf8,previous);return DRIVER_ERROR;}
    port=(uint16_t)(bar&~3u);
    write32(0xcf8,slot+4);
    uint16_t command=in16(0xcfc);
    if (!(command&1)){write32(0xcf8,previous);return DRIVER_ERROR;}
    // No DMA until the resource manager validates both resident buffers.
    out16(0xcfc,(uint16_t)(command&~4u));
    if(!d->claimDma || !d->claimDma((uint32_t)receiveRing,sizeof receiveRing) ||
        !d->claimDma((uint32_t)transmitBuffer,sizeof transmitBuffer)){
        write32(0xcf8,previous);return DRIVER_ERROR;
    }
    out8(port+0x52,0);
    out8(port+0x37,0x10);
    unsigned n=100000;
    while (in8(port+0x37)&0x10) if (!--n){write32(0xcf8,previous);return DRIVER_ERROR;}
    out16(port+0x3c,0); // polling
    out16(0xcfc,(uint16_t)(command|4));
    write32(0xcf8,previous);
    for (unsigned i=0;i<6;++i) d->ethernet.mac[i]=in8((uint16_t)(port+i));
    write32(port+0x30,(uint32_t)receiveRing);
    write32(port+0x20,(uint32_t)transmitBuffer);
    out8(port+0x37,0x0c);
    write32(port+0x44,0xe78a); // 8 KiB, continuous wrap area, own MAC + broadcast
    pciSlot=slot;
    head=0;busy=0;
    d->stopNetwork=stop_network;
    d->ethernet.link=link;
    d->ethernet.send=send_frame;
    d->ethernet.receive=receive_frame;
    return DRIVER_READY;
}
