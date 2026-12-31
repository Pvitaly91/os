// Built only as a test module, never installed in the normal system image.
#include "apps/user_api.hpp"
using namespace os::user;
extern "C" void app_main(unsigned) {
    if(invoke(Call::Version)!=Abi)exit(1);
#if defined(TEST_PREVIEW_FAULT)
    if(ipcOpen("os.preview")!=Ok)exit(2);
    IpcMessage msg{};
    if(ipcReceive(msg,500)!=Ok)exit(3);
    log("FIXTURE PREVIEW FAULT\r\n");
    __asm {
        _emit 0x0f
        _emit 0x0b
    }
#elif defined(TEST_PANEL_FAULT)
    PanelRequest q{};SurfaceView view{};
    if(invoke(Call::PanelReceive,address(&q))!=Ok || q.x>=0 ||
       surfaceAcquire(SurfacePanel,view)!=Ok || !view.token)exit(2);
    auto* pixels=reinterpret_cast<uint32_t*>(view.address);
    for(uint32_t i=0;i<view.bytes/4;++i)pixels[i]=0xff00ff;
    if(surfaceSubmit(SurfacePanel,view,{0,0,int(view.width),int(view.height)})!=Ok)exit(3);
    log("FIXTURE PANEL STAGED FAULT\r\n");
    __asm {
        _emit 0x0f
        _emit 0x0b
    }
#elif defined(TEST_DISPLAY_TIMEOUT)
    DisplayRequest q{};
    if(invoke(Call::DisplayReceive,address(&q))!=Ok || !q.token)exit(2);
    log("FIXTURE DISPLAY ACTIVE TIMEOUT\r\n");
    for(;;){__asm nop}
#elif defined(TEST_WM_FAULT)
    WmRequest q{};WmResponse bad{};
    if(invoke(Call::WmReceive,address(&q))!=Ok || !q.token)exit(2);
    bad.token=q.token+1;
    if(invoke(Call::WmReply,address(&bad))!=BadArgument)exit(3);
    log("FIXTURE WINMGR INVALID REPLY FAULT\r\n");
    __asm {
        _emit 0x0f
        _emit 0x0b
    }
#elif defined(TEST_DIALOG_EXIT)
    // Simulate a valid image that cannot initialize, after kernel allocations.
    void* memory=allocate(8192);
    if(!memory)exit(1);
    log("FIXTURE DIALOG INIT FAILED\r\n");
    // Deliberately leave the allocation to process teardown.
    exit(2);
#elif defined(TEST_EDITOR_EXIT)
    void* memory=allocate(8192);
    if(!memory)exit(1);
    log("FIXTURE EDITOR INIT FAILED\r\n");
    exit(2);
#else
#error Test kind required
#endif
    exit(4);
}
