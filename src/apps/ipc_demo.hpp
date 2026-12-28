#pragma once
#include <stdint.h>
namespace os::ipc_demo {
constexpr char Service[]="os.ipc.echo";
constexpr char Client[]="os.ipc.client";
constexpr uint32_t Ping=1, Pong=2, Stop=3, Stopped=4, Fault=5;
}
