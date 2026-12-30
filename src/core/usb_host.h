#pragma once
#include <stdint.h>

// Independent, versioned Ring 0 USB host controller contract. All buffers
// are kernel-owned and remain valid until the terminal transfer result.
#define OS_USB_HOST_ABI 2u
enum { USB_HC_UNKNOWN, USB_HC_UHCI, USB_HC_OHCI, USB_HC_EHCI, USB_HC_XHCI };
enum { USB_OK, USB_PENDING, USB_INVALID, USB_NO_DEVICE, USB_BUSY, USB_NO_MEMORY,
       USB_UNSUPPORTED, USB_IO_ERROR, USB_STALL, USB_TIMEOUT, USB_CANCELLED, USB_DISCONNECTED };
enum { USB_LOW=1, USB_FULL=2, USB_HIGH=4, USB_SUPER=8, USB_SUPER_PLUS=16 };
enum { USB_CONTROL, USB_ISOCHRONOUS, USB_BULK, USB_INTERRUPT };
enum { USB_OUT, USB_IN };
enum { USB_PORT_CONNECTED=1, USB_PORT_ENABLED=2, USB_PORT_POWERED=4,
       USB_PORT_RESETTING=8, USB_PORT_SUSPENDED=16, USB_PORT_OVERCURRENT=32 };
enum { USB_PORT_RESET=1, USB_PORT_POWER_ON, USB_PORT_POWER_OFF, USB_PORT_SUSPEND,
       USB_PORT_RESUME, USB_PORT_CLEAR_CHANGE, USB_PORT_DISABLE };
typedef struct { uint32_t type,ports,speeds,maxTransfer; } UsbHostCaps;
typedef struct { uint32_t flags,changes,speed; } UsbPortStatus;
// parent=0 for the root hub; the manager translates handles into HCD cookies.
// The HCD owns topology/route strings, transaction translators and addresses.
typedef struct { uint32_t parent,port,speed,maxPacket0; } UsbDeviceConfig;
typedef struct { uint32_t number,direction,type,maxPacket,interval,maxBurst,mult; } UsbEndpointConfig;
typedef struct {
    void* buffer;
    uint32_t bytes,timeoutMs,direction;
    uint8_t setup[8]; // control-only, wire-format USB setup packet
} UsbTransfer;
typedef struct { uint32_t status,actual; } UsbCompletion;
typedef struct {
    uint32_t abi,bytes;
    uint32_t (*portStatus)(void*,uint32_t,UsbPortStatus*);
    uint32_t (*portCommand)(void*,uint32_t,uint32_t);
    uint32_t (*openDevice)(void*,const UsbDeviceConfig*,uint32_t*);
    uint32_t (*addressDevice)(void*,uint32_t); // SET_ADDRESS or controller-native command
    uint32_t (*closeDevice)(void*,uint32_t);
    uint32_t (*openEndpoint)(void*,uint32_t,const UsbEndpointConfig*,uint32_t*);
    uint32_t (*closeEndpoint)(void*,uint32_t);
    uint32_t (*resetEndpoint)(void*,uint32_t); // after CLEAR_FEATURE(ENDPOINT_HALT)
    uint32_t (*submit)(void*,uint32_t,uint32_t,const UsbTransfer*);
    uint32_t (*cancel)(void*,uint32_t);
    // USB_PENDING: still owns the buffer. USB_OK: terminal result consumed.
    uint32_t (*result)(void*,uint32_t,UsbCompletion*);
    // Must positively guarantee all DMA is quiesced before USB_OK.
    // accessible=0 means PCI function vanished: do not access its registers.
    uint32_t (*stop)(void*,uint32_t accessible);
    uint32_t (*configureHub)(void*,uint32_t device,uint32_t ports,uint32_t thinkTime,uint32_t multiTT);
} UsbHcdOps;
typedef struct {
    uint32_t abi,bytes;
    uint32_t (*bind)(uint32_t deviceId,const UsbHostCaps*,const UsbHcdOps*,void*,uint32_t*);
    uint32_t (*unbind)(uint32_t controller);
    uint32_t (*portStatus)(uint32_t controller,uint32_t port,UsbPortStatus*);
    uint32_t (*portCommand)(uint32_t controller,uint32_t port,uint32_t command);
    uint32_t (*openDevice)(uint32_t controller,const UsbDeviceConfig*,uint32_t*);
    uint32_t (*addressDevice)(uint32_t device);
    uint32_t (*closeDevice)(uint32_t device);
    uint32_t (*openEndpoint)(uint32_t device,const UsbEndpointConfig*,uint32_t*);
    uint32_t (*closeEndpoint)(uint32_t endpoint);
    uint32_t (*resetEndpoint)(uint32_t endpoint);
    uint32_t (*submit)(uint32_t endpoint,const UsbTransfer*,uint32_t*);
    uint32_t (*cancel)(uint32_t ticket);
    uint32_t (*result)(uint32_t ticket,UsbCompletion*);
    uint32_t (*configureHub)(uint32_t device,uint32_t ports,uint32_t thinkTime,uint32_t multiTT);
} UsbHostApi;
static __inline uint32_t usb_pci_type(uint32_t pciClass){
    if((pciClass>>16)!=0x0c03u)return USB_HC_UNKNOWN;
    switch((pciClass>>8)&255u){
    case 0:return USB_HC_UHCI;case 0x10:return USB_HC_OHCI;
    case 0x20:return USB_HC_EHCI;case 0x30:return USB_HC_XHCI;
    default:return USB_HC_UNKNOWN;
    }
}
static __inline const char* usb_controller_name(uint32_t type){
    switch(type){case USB_HC_UHCI:return "UHCI";case USB_HC_OHCI:return "OHCI";
    case USB_HC_EHCI:return "EHCI";case USB_HC_XHCI:return "xHCI";default:return "Unknown USB";}
}
static __inline int usb_host_valid(const UsbHostApi* api){
    return api&&api->abi==OS_USB_HOST_ABI&&api->bytes==sizeof(*api)&&api->bind&&api->unbind&&
        api->portStatus&&api->portCommand&&api->openDevice&&api->addressDevice&&api->closeDevice&&
        api->openEndpoint&&api->closeEndpoint&&api->resetEndpoint&&api->submit&&api->cancel&&api->result&&api->configureHub;
}
