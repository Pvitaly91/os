#pragma once
#include <stdint.h>
namespace os::application_demo {
struct WorkerArgs { uint32_t steps,interval,exitCode,expectOrphan; };
}
