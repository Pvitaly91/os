#pragma once
#include "apps/user_libraries.hpp"
#include "core/system_api.hpp"
namespace os::user {
// The sole architecture-specific bootstrap. All subsequent calls use the
// versioned table, and the existing loader pins it until process exit.
inline uint32_t openSystem(os::system::Api& out) {
    out={};
    LibraryView view{};
    const auto rc=libraryOpen(module::Id::SystemLib,view);
    if(rc!=Ok)return rc;
    if(!validLibrary(view,module::Id::SystemLib))return InvalidImage;
    const auto start=reinterpret_cast<os::system::Start>(view.entry);
    const auto status=start(os::system::ApiVersion,sizeof(out),&out);
    return status!=Ok?status:os::system::valid(out)?Ok:InvalidImage;
}
}
