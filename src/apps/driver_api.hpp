#pragma once
#include "apps/user_api.hpp"
#include "core/driver_manager.hpp"
namespace os::user {
inline uint32_t driverCatalog(driver::Catalog& out){return invoke(Call::DriverCatalog,address(&out));}
inline uint32_t driverRead(uint32_t index,driver::Record& out){
    const driver::ReadRequest req{index,address(&out)};return invoke(Call::DriverRecord,address(&req));
}
inline uint32_t driverConfigure(const driver::SetRequest& req){return invoke(Call::DriverConfigure,address(&req));}
}