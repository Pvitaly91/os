#pragma once
#include "core/interrupt_api.h"
#include "core/apic_topology.hpp"
namespace os::x86 {
bool startApic();
bool apicActive();
bool apicClock();
bool apicAttach(unsigned,IrqHandler);
bool apicDetach(unsigned,IrqHandler);
bool apicDispatch(unsigned,volatile InterruptStats&);
void apicError(volatile InterruptStats&);
void stopApic(bool rollback);
uint32_t apicLocalAddress();
unsigned apicIoCount();
bool apicIoInfo(unsigned,uint32_t& address,uint32_t& first,uint32_t& pins);
unsigned apicCpuCount();
unsigned apicBspId();
}
