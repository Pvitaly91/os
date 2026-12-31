#pragma once
#include "storage/block.h"
namespace os::x86::nvme {
using Claim=bool(*)(uint32_t owner,unsigned slot,uint32_t base,uint32_t bytes);
using Enable=bool(*)(uint32_t owner);
using Disable=bool(*)(uint32_t owner);
bool start(uint32_t owner,uint32_t base,uint32_t bytes,Claim claim,Enable enable);
bool ready(uint32_t owner);
unsigned count();
BlockDevice* device(unsigned index);
bool identity(unsigned index,uint32_t& owner,uint32_t& nsid);
bool queueIdentity(unsigned index,uint32_t& owner,unsigned& queue);
void enableIrq(uint32_t owner);
void interrupt();
bool quarantine(uint32_t owner);
bool stopAll(Disable disable);
}
