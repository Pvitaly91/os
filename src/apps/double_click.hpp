#pragma once
#include "core/devices.h"

namespace os::app {
// A click pair belongs to one visible item and requires a real intervening
// button release. Time is measured in the OS's existing 100 Hz PIT ticks.
struct DoubleClick {
    static constexpr uint32_t Timeout=50; // 500 ms
    static constexpr int Radius=5;       // native pixels, per axis
    bool armed=false,released=false;
    unsigned item=0;
    int x=0,y=0;
    uint32_t when=0;
    void reset(){armed=released=false;}
    bool near(const Pointer& p) const {
        return int64_t(p.x)-x>=-Radius && int64_t(p.x)-x<=Radius &&
               int64_t(p.y)-y>=-Radius && int64_t(p.y)-y<=Radius;
    }
    // Observe even the movement/release events consumed by window chrome.
    void observe(const Pointer& p){
        if(!armed)return;
        if((p.buttons&~1u) || (p.pressed&~1u) || !near(p)){reset();return;}
        if(!(p.buttons&1) && !(p.pressed&1))released=true;
    }
    bool press(unsigned row,const Pointer& p,uint32_t now){
        if(!(p.pressed&1) || (p.buttons&~1u) || (p.pressed&~1u)){reset();return false;}
        if(armed && released && item==row && near(p) && uint32_t(now-when)<=Timeout){reset();return true;}
        armed=true;released=false;item=row;x=p.x;y=p.y;when=now;return false;
    }
};
}
