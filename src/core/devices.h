#pragma once
#include <stdint.h>
#include <stddef.h>
#include "core/usb_host.h"
#include "core/display.h"
#include "core/memory_api.h"
#include "core/interrupt_api.h"
#include "core/boot_info.h"
#define OS_MODULE_ABI 38u

// All tables belong to the kernel, callbacks to resident drivers.
// Text cells use the installed 8x16 glyph set.
enum { K_ESC=256, K_TAB, K_ENTER, K_BACK, K_UP, K_DOWN, K_LEFT, K_RIGHT,
       K_F2, K_F3, K_F5, K_F7, K_F10, K_F4, K_F8, K_F9, K_POINTER, K_F6, K_F11, K_F12,
       K_F1, K_HOME, K_END, K_PAGEUP, K_PAGEDOWN, K_INSERT, K_DELETE, K_WINDOW_REFRESH, K_WINDOW_CYCLE, K_TASK_REFRESH,
       K_COPY, K_CUT, K_PASTE, K_SELECT_ALL, K_SELECT_LEFT, K_SELECT_RIGHT,
       K_SELECT_UP, K_SELECT_DOWN, K_SELECT_HOME, K_SELECT_END, K_DELETE_PERMANENT, K_UNDO, K_REDO, K_DROP, K_START, K_SCROLL_UP, K_SCROLL_DOWN };
// Low three bits are physical buttons; high bits snapshot keyboard modifiers. Pressed contains only physical edges.
enum { PointerButtons=7u, PointerCtrl=256u, PointerShift=512u };
typedef struct { int dx,dy; unsigned buttons; int x,y,column,row; unsigned pressed; } Pointer;
typedef struct {
    int (*next)(Pointer*);
    int mouse;
    const volatile uint32_t* dropped;
    int (*poll)(Pointer*);
    int (*ready)(void);
} InputDevice;
typedef struct { void (*tone)(unsigned hz); } Sound;
typedef struct {
    uint8_t mac[6];
    int (*link)(void);
    int (*send)(const uint8_t*,unsigned);
    int (*receive)(uint8_t*,unsigned);
} Ethernet;
typedef struct {
    uint32_t abi, bytes;
    Display display;
    InputDevice input;
    Sound sound;
    Ethernet ethernet;
    const OsMemory* videoMemory;
    const OsInterrupts* interrupts;
    int (*mapMmio)(uint32_t physical,uint32_t bytes);
    void (*stopNetwork)(void);
    uint32_t pciTarget; // exact BDF, UINT32_MAX for non-PCI/unknown
    int (*claimDma)(uint32_t physical,uint32_t bytes); // during driver start only
    const UsbHostApi* usb; // optional extension, only exposed to USB HCDs
    const BootFramebuffer* firmwareDisplay; // optional GOP, display drivers only
} Devices;
enum { DRIVER_ERROR=-1, DRIVER_ABSENT=0, DRIVER_READY=1 };
typedef int (*DriverStart)(Devices*);
#define OS_DEVICES_BASE_BYTES ((uint32_t)(sizeof(Devices)-sizeof(const BootFramebuffer*)-sizeof(const UsbHostApi*)))
#define OS_DEVICES_USB_BYTES ((uint32_t)(sizeof(Devices)-sizeof(const BootFramebuffer*)))
static __inline const UsbHostApi* devices_usb(const Devices* d){
    return d&&d->abi==OS_MODULE_ABI&&(d->bytes==OS_DEVICES_USB_BYTES||d->bytes==sizeof(Devices))&&usb_host_valid(d->usb)?d->usb:0;
}
static __inline const BootFramebuffer* devices_firmware_display(const Devices* d){
    return d&&d->abi==OS_MODULE_ABI&&d->bytes==sizeof(Devices)?d->firmwareDisplay:0;
}
static __inline int accepts_devices(const Devices* d) {
    return d && d->abi==OS_MODULE_ABI && (d->bytes==OS_DEVICES_BASE_BYTES||d->bytes==OS_DEVICES_USB_BYTES||d->bytes==sizeof(Devices));
}




