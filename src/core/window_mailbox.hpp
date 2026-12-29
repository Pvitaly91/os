#pragma once
#include "core/ipc.hpp"

namespace os::window {
// Close is an out-of-band sticky request: a stalled client must not lose it
// behind motion or key traffic. Saturation explicitly resynchronizes rather
// than replaying an incomplete sequence of button edges.
class Mailbox {
    ipc::Queue<user::WindowEvent,32> queue{};
    user::WindowEvent close{},reset{};
    bool closing=false,resync=false;
    static bool soft(const user::WindowEvent& e){
        return e.kind==user::WinMove || e.kind==user::WinResize || e.kind==user::WinFocus || e.kind==user::WinDismissPopup;
    }
public:
    uint32_t lost=0,coalesced=0;
    bool pending() const{return closing || resync || queue.count;}
    void post(const user::WindowEvent& e){
        using namespace user;
        if(e.kind==WinClose){close=e;closing=true;return;}
        if(auto* last=queue.last())if(last->kind==e.kind && (soft(e) ||
            (e.kind==WinPointer && !e.pressed && !last->pressed && e.buttons==last->buttons))){
            *last=e;++coalesced;return;
        }
        if(queue.push(e)==Ok)return;
        // All current geometry and focus are present in the event snapshot.
        // Drop obsolete state updates first, preserving input FIFO order.
        for(unsigned i=0;i<queue.count;++i)if(soft(queue.messages[(queue.head+i)%32])){
            for(unsigned j=i;j+1<queue.count;++j)queue.messages[(queue.head+j)%32]=queue.messages[(queue.head+j+1)%32];
            --queue.count;++coalesced;resync=true;reset=e;reset.kind=WinInputReset;reset.pressed=0;queue.push(e);return;
        }
        lost+=queue.count+1;queue={};reset=e;reset.kind=WinInputReset;reset.pressed=0;resync=true;
    }
    uint32_t pop(user::WindowEvent& out){
        if(closing){out=close;closing=false;return user::Ok;}
        if(resync){out=reset;resync=false;return user::Ok;}
        return queue.pop(out);
    }
};
}
