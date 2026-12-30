#pragma once
#include "core/device_inventory.hpp"
#include "core/driver_manager.hpp"
#include "core/pnp_manager.hpp"
#include "core/hardware_resources.hpp"
#include "core/usb_host.h"

namespace os::x86 {
void discoverDevices();
uint32_t matchDriver(const driver::Spec&);
void reportDriver(const driver::Record&,bool mouse);
void reportMountedDevices();
bool releaseDevices();
device::Catalog deviceCatalog();
bool deviceRecord(uint32_t index,device::Record& out);
bool driverResources(const driver::Spec&,uint32_t id);
void pollPlugAndPlay(uint32_t ticks,bool allowStart);
int pollUsbInput(Pointer*); bool usbInputReady(); bool usbMousePresent(); unsigned usbPointerFlags();
pnp::Status pnpStatus();
resource::Catalog resourceCatalog();
bool resourceRecord(uint32_t index,resource::Record& out);
bool claimDma(module::Id module,uint32_t id,uint32_t base,uint32_t bytes);
void releaseDma(uint32_t id);
extern const UsbHostApi usbHostApi;
bool usbBound(uint32_t id);
bool usbDetach(uint32_t id);
int mapOwnedMmio(uint32_t id,uint32_t base,uint32_t bytes);
}
