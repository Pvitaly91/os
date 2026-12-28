#include "core/devices.h"
#include "io.h"

// QEMU pc, conventional RTL8139 (not C+), PCI bus 0, function 0, port BAR.
// No guest NIC is attached in the standard profile. No link-layer frames are
// emitted at initialisation. Buffers are private to this resident image.
static uint16_t port;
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
static int link(void) { return !(in8(port+0x58)&4); }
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
    if (!data || capacity<Frame) return -1;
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
int driver_main(Devices* d) {
    if (!accepts_devices(d)) return DRIVER_ERROR;
    uint32_t slot=0;
    for (unsigned i=0;i<32;++i) {
        uint32_t address=0x80000000u|(i<<11);
        write32(0xcf8,address);
        if (read32(0xcfc)==0x813910ec) { slot=address; break; }
    }
    if (!slot) return DRIVER_ABSENT;
    write32(0xcf8,slot+0x10);
    uint32_t bar=read32(0xcfc);
    if (!(bar&1) || bar<0x1001 || bar>0xff01) return DRIVER_ERROR;
    port=(uint16_t)(bar&~3u);
    write32(0xcf8,slot+4);
    uint16_t command=in16(0xcfc);
    if (!(command&1)) return DRIVER_ERROR;
    out8(port+0x52,0);
    out8(port+0x37,0x10);
    unsigned n=100000;
    while (in8(port+0x37)&0x10) if (!--n) return DRIVER_ERROR;
    out16(port+0x3c,0); // polling
    out16(0xcfc,(uint16_t)(command|4));
    for (unsigned i=0;i<6;++i) d->ethernet.mac[i]=in8((uint16_t)(port+i));
    write32(port+0x30,(uint32_t)receiveRing);
    write32(port+0x20,(uint32_t)transmitBuffer);
    out8(port+0x37,0x0c);
    write32(port+0x44,0xe78a); // 8 KiB, continuous wrap area, own MAC + broadcast
    d->ethernet.link=link;
    d->ethernet.send=send_frame;
    d->ethernet.receive=receive_frame;
    return DRIVER_READY;
}
