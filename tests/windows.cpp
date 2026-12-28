#include "core/windows.hpp"
#include "core/tasks.hpp"
#include "core/window_mailbox.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define CHECK(v) do {if(!(v)){std::fprintf(stderr,"windows.cpp:%d %s\n",__LINE__,#v);std::exit(1);}}while(0)
int main() {
    using namespace os;
    {
        window::Mailbox mailbox;
        user::WindowEvent e{},out{};e.kind=user::WinPointer;
        for(unsigned i=0;i<1000;++i){e.x=int(i);mailbox.post(e);}
        CHECK(mailbox.coalesced==999 && !mailbox.lost && mailbox.pop(out)==user::Ok && out.x==999);
        for(unsigned i=0;i<32;++i){e.kind=user::WinKey;e.key=i;mailbox.post(e);}
        e.kind=user::WinClose;mailbox.post(e);CHECK(mailbox.pop(out)==user::Ok && out.kind==user::WinClose);
        e.kind=user::WinKey;mailbox.post(e);CHECK(mailbox.lost==33 && mailbox.pop(out)==user::Ok && out.kind==user::WinInputReset && !mailbox.pending());
    }
    window::Table w{};
    const auto a=w.add(1,{0,0,100,100},"Files");
    const auto b=w.add(2,{50,50,100,100},"Editor A");
    const auto c=w.add(3,{75,75,100,100},"Editor B");
    CHECK(a!=b && b!=c && w.count()==3 && w.focus()==c && w.hit(80,80)==c);
    CHECK(w.raise(a) && w.hit(80,80)==a && w.hit(120,120)==c);
    CHECK(w.minimize(a) && w.focus()==c && w.hit(80,80)==c);
    CHECK(w.remove(c) && w.focus()==b && w.find(3)==window::None);
    CHECK(w.minimize(b) && w.focus()!=window::None && w.at(w.focus())->minimized && w.hit(80,80)==window::None);
    CHECK(w.raise(a) && w.hit(80,80)==a);
    CHECK(w.add(4,{10,10,20,20},"Fourth")!=window::None);
    CHECK(w.add(5,{10,10,20,20},"Fifth")!=window::None);
    for(unsigned i=6;i<=window::Capacity+1;++i) CHECK(w.add(i,{0,0,10,10},"App")!=window::None);
    CHECK(w.add(99,{0,0,10,10},"Overflow")==window::None && w.add(1,{1,1,2,2},"Duplicate")==window::None);
    auto q=window::intersect({10,10,80,80},{70,40,40,80});
    CHECK(q.x==70 && q.y==40 && q.w==20 && q.h==50);
    // 16 two-byte letters cannot fit into 31 bytes of taskbar title storage.
    window::Table names{};
    char longTitle[33]{};
    for(unsigned i=0;i<32;i+=2){longTitle[i]=char(0xd0);longTitle[i+1]=char(0x86);}
    const auto name=names.add(7,{0,0,300,200},longTitle);
    CHECK(name!=window::None && names.at(name)->title[30]=='>' && names.at(name)->title[31]==0);
    for(unsigned i=0;i<30;++i)CHECK(names.at(name)->title[i]==longTitle[i]);
    CHECK(names.title(name,u8"Привіт.txt") && !strcmp(names.at(name)->title,u8"Привіт.txt"));
    CHECK(names.title(name,longTitle) && names.at(name)->title[30]=='>' && names.at(name)->title[31]==0);
    CHECK(names.title(name,"new.cfg") && !strcmp(names.at(name)->title,"new.cfg") && names.at(name)->owner==7);
    window::Table modal{};
    auto p1=modal.add(11,{0,0,100,100},"Owner A");
    auto d1=modal.add(12,{5,5,70,70},"Dialog A");
    CHECK(modal.setModal(d1,11));
    auto p2=modal.add(13,{0,0,100,100},"Owner B");
    auto d2=modal.add(14,{5,5,70,70},"Dialog B");
    CHECK(modal.setModal(d2,13) && modal.modalTarget(p1)==d1 && modal.modalTarget(p2)==d2);
    CHECK(modal.raise(p1) && modal.focus()==d1 && modal.raise(p2) && modal.focus()==d2);
    CHECK(!modal.minimize(p1) && !modal.minimize(d2) && !modal.setModal(p2,14));
    auto nested=modal.add(15,{6,6,60,60},"Nested");CHECK(modal.setModal(nested,12));
    CHECK(modal.raise(p1) && modal.focus()==nested && !modal.setModal(p1,15));
    CHECK(modal.remove(nested) && modal.raise(p1) && modal.focus()==d1);
    CHECK(modal.remove(d1) && modal.raise(p1) && modal.focus()==p1);
    task::Table t{};
    CHECK(t.create(module::Id::Window,98304,true,0x100000,3)==task::None);
    CHECK(t.create(module::Id::Window,98304,true,0x100000,0,true)==task::None);
    const auto client=t.create(module::Id::Window,98304,true,0x100000,3,true);
    CHECK(client!=task::None && t.foreground()==task::None && t.dispatch()==client);
    CHECK(!t.preempt() && t.preempt(true) && t.dispatch()==client && t.at(client)->preemptions==1);
    CHECK(t.suspend(app::TaskState::WaitingIpc) && t.wake(client) && t.dispatch()==client);
    CHECK(t.suspend(app::TaskState::Exited) && t.reap(client));
    const auto root=t.create(module::Id::Manager,98304);
    CHECK(t.dispatch()==root);
    const auto e1=t.create(module::Id::Editor,98304,false,0x100000,3,true);
    const auto e2=t.create(module::Id::Editor,98304,false,0x101000,3,true);
    CHECK(e1!=task::None && e2!=task::None && t.at(e1)->windowed && t.at(e1)->privilege==3 && t.at(e2)->privilege==3 && !t.at(e1)->parent && t.foreground()==root);
    CHECK(t.suspend(app::TaskState::WaitingWindow) && t.dispatch()==e1 && t.suspend(app::TaskState::WaitingInput));
    CHECK(t.dispatch()==e2 && t.suspend(app::TaskState::WaitingWindow));
    CHECK(t.wake(root) && t.dispatch()==root && t.suspend(app::TaskState::Exited) && t.reap(root));
    CHECK(t.foreground()==task::None && t.size()==2 && t.wake(e1) && t.dispatch()==e1 && t.suspend(app::TaskState::Exited) && t.reap(e1));
    CHECK(t.wake(e2) && t.dispatch()==e2 && t.suspend(app::TaskState::Exited) && t.reap(e2) && !t.size());
    std::puts("PASS window slots, z-order, focus, minimized broker, clipping and independent GUI task lifetime");
}
