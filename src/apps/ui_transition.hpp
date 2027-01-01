#pragma once
#include <stdint.h>
namespace os::app {
// Tick differences are modulo 2^32. A delayed wake jumps straight to the
// state appropriate for this tick; there is no backlog of animation frames.
struct Transition {
    uint32_t start=0,duration=0;
    void begin(uint32_t now,uint32_t ticks){start=now;duration=ticks;}
    void cancel(){duration=0;}
    void finishAt(uint32_t now){start=now-duration;}
    bool active()const{return duration!=0;}
    unsigned sample(uint32_t now,unsigned (*ease)(unsigned,unsigned)){
        const auto elapsed=now-start;
        if(!ease || elapsed>=duration){cancel();return 255;}
        return ease(elapsed,duration);
    }
};
// A short pulse when entering or pressing a control. Only the mark needs
// repainting. Repeated motion within one target never extends its deadline.
struct PointerPulse {
    Transition timing;
    int hover=-1,mark=-1;
    bool pressed=false;
    bool point(int hit,bool down,uint32_t now){
        if(hit==hover && !down)return false;
        hover=hit;
        if(hit<0)return false;
        mark=hit;pressed=down;timing.begin(now,down?10:13);
        return true;
    }
    unsigned opacity(uint32_t now,unsigned (*ease)(unsigned,unsigned)){
        const auto value=timing.sample(now,ease);
        return (255-value)*(pressed?255:165)/255;
    }
};
}
