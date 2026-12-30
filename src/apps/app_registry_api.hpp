#pragma once
#include "core/app_registry.hpp"
#include "apps/user_api.hpp"
namespace os::user {
inline uint32_t registryRead(AppRegistrySnapshot& data){return invoke(Call::AppRegistryRead,address(&data));}
inline uint32_t registryDetails(const Path& path,AppDetails& out){ApplicationMetadataRequest q{address(path.text()),address(&out)};return invoke(Call::AppRegistryDetails,address(&q));}
inline uint32_t registryControl(AppRegistryOperation op,const Path& path,uint32_t revision){AppRegistryRequest q{op,address(path.text()),revision};return invoke(Call::AppRegistryControl,address(&q));}
}
