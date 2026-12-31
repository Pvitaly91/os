#pragma once
#include "apps/system_library.hpp"

namespace os::system {
// Optional per-process client. Prefer storing it for the lifetime of the
// application; the kernel pins the library and shares read-only pages.
struct Client {
    Api api{};
    Status open(){return os::user::openSystem(api);}
    explicit operator bool()const{return valid(api);}
};
}
