#pragma once
#include "apps/user_api.hpp"
#include "core/device_inventory.hpp"
#include "core/pnp_manager.hpp"
#include "core/hardware_resources.hpp"

namespace os::user {
// No device privileges are acquired: only sanitized read-only records.
inline uint32_t deviceCatalog(device::Catalog& out){
    return invoke(Call::DeviceCatalog,address(&out));
}
inline uint32_t pnpStatus(pnp::Status& out){
    return invoke(Call::PnpStatus,address(&out));
}
inline uint32_t deviceRead(uint32_t index,device::Record& out){
    const device::ReadRequest q{index,address(&out)};
    return invoke(Call::DeviceRecord,address(&q));
}
inline uint32_t resourceCatalog(resource::Catalog& out){
    return invoke(Call::ResourceCatalog,address(&out));
}
inline uint32_t resourceRead(uint32_t index,resource::Record& out){
    const resource::ReadRequest q{index,address(&out)};
    return invoke(Call::ResourceRecord,address(&q));
}
}
