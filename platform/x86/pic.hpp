#pragma once
#include "core/interrupt_api.h"

namespace os::x86 {
// All updates are serialized with IF clear. IRQ2 belongs to the cascade.
// IRQ0 belongs to the kernel clock and cannot be claimed by a driver.
template<class Ports> class Pic8259 {
    enum { Master=0x20, Slave=0xa0, Eoi=0x20, ReadIsr=0x0b };
    uint16_t mask;
    IrqHandler handlers[16];
    void apply() {
        if ((mask&0xff00)==0xff00) mask|=4;
        else mask&=~4u;
        Ports::write(Slave+1,uint8_t(mask>>8));
        Ports::write(Master+1,uint8_t(mask));
    }
    static bool real(unsigned port) {
        Ports::write(port,ReadIsr);
        return (Ports::read(port)&0x80)!=0;
    }
public:
    static constexpr unsigned First=0x20;
    void stop() { mask=0xffff; apply(); }
    void initialize() {
        stop();
        for (auto& handler:handlers) handler=nullptr;
        // ICW1..4: edge triggered, vector bases, cascade wiring, 8086 mode.
        Ports::write(Master,0x11); Ports::write(Slave,0x11);
        Ports::write(Master+1,First); Ports::write(Slave+1,First+8);
        Ports::write(Master+1,4); Ports::write(Slave+1,2);
        Ports::write(Master+1,1); Ports::write(Slave+1,1);
        stop();
    }
    void clock() { mask&=~1u; apply(); }
    bool attach(unsigned line,IrqHandler handler) {
        if (!line || line==2 || line>=16 || !handler || handlers[line]) return false;
        handlers[line]=handler;
        mask&=~(1u<<line);
        apply();
        return true;
    }
    bool detach(unsigned line,IrqHandler handler) {
        if (line>=16 || !handler || handlers[line]!=handler) return false;
        mask|=1u<<line;
        apply();
        handlers[line]=nullptr;
        return true;
    }
    void dispatch(unsigned line,volatile InterruptStats& stats) {
        if (line>=16) { ++stats.unhandled; return; }
        // A spurious IRQ15 leaves the master cascade in service. A
        // spurious IRQ7 needs no EOI at all.
        if ((line==7 && !real(Master)) || (line==15 && !real(Slave))) {
            ++stats.spurious;
            if (line==15) Ports::write(Master,Eoi);
            return;
        }
        if (line==0) ++stats.ticks;
        else if (handlers[line]) {
            if (line==1) ++stats.keyboard;
            if (line==12) ++stats.mouse;
            handlers[line]();
        } else {
            ++stats.unhandled;
            mask|=1u<<line;
            apply();
        }
        if (line>=8) Ports::write(Slave,Eoi);
        Ports::write(Master,Eoi);
    }
};
}
