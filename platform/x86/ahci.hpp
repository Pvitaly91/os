#pragma once
#include "storage/block.h"
namespace os::x86::ahci {
using Claim = bool(*)(uint32_t owner,unsigned port,uint32_t base,uint32_t bytes);
using Disable = bool(*)(uint32_t owner);
bool start(uint32_t owner,uint32_t base,uint32_t bytes,Claim claim);
bool ready(uint32_t owner);
unsigned count();
BlockDevice* device(unsigned index);
bool identity(unsigned index,uint32_t& owner,unsigned& port);
bool quarantine(uint32_t owner);
bool stopAll(Disable disable);
}
