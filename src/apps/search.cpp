#include "apps/user_libraries.hpp"
#include "apps/file_search_view.hpp"

namespace {
using namespace os;
using namespace os::user;
struct SearchWindow {
    UserGdi gdi{};UserGui gui{};WindowInfo win{};SurfaceView surface{};
    bool acquire(){
        if(surfaceAcquire(win.handle,surface)!=Ok)return false;
        const GdiSurface target{reinterpret_cast<uint32_t*>(surface.address),surface.width,surface.height,surface.stride,surface.bytes/4};
        return gdi.surface(&target)!=0;
    }
    bool present(){return surfaceSubmit(win.handle,surface,{0,0,int(win.width),int(win.height)})==Ok;}
};
}
extern "C" void app_main(unsigned){
    SearchWindow v;uint8_t atlas[SurfaceFontBytes];char scope[MaxPath]{};
    // A regular launch has no arguments; Files supplies a canonical scope.
    const auto bytes=appArguments(scope,sizeof scope);
    if(failed(bytes)||bytes>sizeof scope|| (bytes&&scope[bytes-1]))scope[0]=0;
    if(!openGdi(nullptr,v.gdi)||!openGui(v.gdi.draw,nullptr,v.gui)||
        invoke(Call::SurfaceFont,address(atlas))!=Ok||!v.gdi.fontRows(atlas,sizeof atlas))exit(1);
    auto rc=windowCreate("File search",680,420,v.win);
    if(rc!=Ok)rc=windowCreate("File search",420,320,v.win);
    if(rc!=Ok)exit(2);
    Path p;{os::search::SearchView<SearchWindow> view{v,scope,nullptr,false,p};view.run();}
    exit();
}
