#pragma once
#include <stdint.h>

namespace os::preview {
// Kernel policy reserves the endpoint and authorizes the request type.
// Keep these constants independent of the user-space codec API.
constexpr char Endpoint[]="os.preview";
constexpr uint32_t RequestType=0x50525631u;
}
