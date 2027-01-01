#include "core/session.hpp"
#include "core/program.hpp"
#include "apps/desktop.hpp"
#ifdef OS_KERNEL_GUI
#include "core/drag_drop.hpp"
#include "physical.hpp"
#include "smp_lock.hpp"
#include "smp_runtime.hpp"
#endif
#include "apps/taskbar_style.hpp"
#include "core/api_error.hpp"
#include "apps/desktop_scene.hpp"
#include "apps/double_click.hpp"
#include "core/display_protocol.hpp"
#include "core/wm_protocol.hpp"
#include "core/windows.hpp"
#include "core/provider_config.hpp"
#include "core/associations.hpp"
#include "core/file_changes.hpp"
#include "core/file_search.hpp"
#include "core/app_registry.hpp"

namespace {
using namespace os;
using namespace os::app;
using module::Id;

// A single active session, as required by the serialized filesystem.
const Platform* machine;
Files* files;
Devices devices;
Session* current;
Services* services;
Action foreground;
ConsoleView viewport;
unsigned buttons;
bool native,displayAttempted,wmAttempted;
desktop::Items* desktopItems;
DoubleClick desktopClicks;
bool desktopFocused,desktopAll;unsigned desktopAnchor;uint32_t desktopRevision;
bool desktopDirty;
bool associationIconsDirty;
FileChanges changes{};
#ifdef OS_KERNEL_GUI
x86::SpinLock changesLock;
#endif
void publishFileChange(char drive){
#ifdef OS_KERNEL_GUI
    x86::IrqSpinGuard guard(changesLock,x86::smpCanSchedule());
#endif
    changes.publish(drive);
}
Preferences attemptedPrefs{};
// These are session policy, not fields of the legacy app-facing Preferences.
unsigned uiBoot,uiNext,uiAttempted;
bool uiFailed;
bool configurationFailed;
bool splitConfiguration;
unsigned pendingConfig,refreshMs=1000;
void paintDesktopFallback();
// Publish a completed desktop mutation after the filesystem transaction.
// The retained background can be recomposed without disturbing open windows.
Error desktopChanged(const Path& path,Error rc) {
    if(rc!=Error::ok || !current->mode.width)return rc;
    const char* p=path.text();
    for(const char* q=desktop::Folder;*q;++q,++p)if(desktop::upper(*p)!=desktop::upper(*q))return rc;
    if(*p && (*p!='\\' || path.name()!=p+1))return rc;
    if(machine->tasks && machine->tasks->storageBusy && machine->tasks->storageBusy()){
        associationIconsDirty=true;return rc;
    }
    if(!services->gui || !services->gui->count()){
        desktopDirty=foreground==Action::Shell;return rc;
    }
    desktopSelection(desktopItems->cursor);
    windowCursor(false);
    gui_backend_desktop_update(paintDesktopFallback,{},{});
    devices.display.present();
    windowCursor(true);
    return rc;
}
// Invalidate idle previews too. Config writes and uncertain commits need
// the same drive revision as ordinary documents, without invoking the compositor.
void notifyFileChange(const Path& path,Error rc){
    if(rc==Error::ok || rc==Error::io || rc==Error::recovery){
        publishFileChange(path.drive());
        if(current && current->mode.width)gui_backend_file_changed();
    }
}
Error fileChanged(const Path& path,Error rc){
    notifyFileChange(path,rc);
    return desktopChanged(path,rc);
}
// Compositing can suspend the caller in a Display Server RPC. Do not
// perform it from inside AssociationSet/Write: the file manager may still
// be in a modal launch transaction. Consume the notification at input time.
void refreshAssociationDesktop(){
    if(!associationIconsDirty)return;
    if(machine->tasks && machine->tasks->storageBusy && machine->tasks->storageBusy())return;
    associationIconsDirty=false;
    Path folder;Path::parse(desktop::Folder,folder);
    desktopChanged(folder,Error::ok);
}
uint32_t clockValue,clockDeadline;
bool clockDue() {
    if(!current || !current->mode.width || !machine->wallClock || !machine->interrupts || !machine->interrupts->stats)return false;
    InterruptStats s{};machine->interrupts->stats(&s);
    return int32_t(s.ticks-clockDeadline)>=0;
}
void updateClock(bool paint) {
    if(!clockDue())return;
    InterruptStats s{};machine->interrupts->stats(&s);
    clockDeadline=s.ticks+(s.frequency?s.frequency:100);
    const uint32_t time=machine->wallClock();
    if(!time || time==clockValue)return;
    clockValue=time;gui_backend_clock(time);
    char stamp[17];os::clock::format(time,stamp);
    machine->log("TASKBAR CLOCK ");machine->log(stamp);machine->log("\r\n");
    if(!paint)return;
    // The window compositor clips all damage above the taskbar. Refresh just
    // the clock strip on the display, without waking an application or changing
    // its GDI target. TASKBAR.APP receives the same snapshot on its next render.
    auto& d=devices.display;
    d.cursor(-1,-1);
    desktop::panelClock(desktop::Layout(current->mode),time,d.fill,
        [&](int x,int y,int,unsigned ink,const char* label){d.text(x,y,ink,label);});
    d.present();
    if(services->mouse)d.cursor(current->pointerX,current->pointerY);
}
bool monitorRefresh(bool consume) {return machine->tasks && machine->tasks->refreshTaskMonitor && machine->tasks->refreshTaskMonitor(consume);}
unsigned ps2PointerFlags=0;bool usbFirst=true;
bool inputReady(){return (devices.input.ready&&devices.input.ready())||(machine->usbInputReady&&machine->usbInputReady());}
int mergedInput(Pointer* p){
    if(services)services->mouse=devices.input.mouse||(machine->usbMousePresent&&machine->usbMousePresent());
    Pointer local{};
    for(unsigned i=0;i<2;++i){const bool usb=(i==0)==usbFirst;int k=usb?(machine->pollUsbInput?machine->pollUsbInput(&local):0):(devices.input.poll?devices.input.poll(&local):0);
        if(!k)continue;usbFirst=!usb;
        if(k==K_POINTER){if(!usb){ps2PointerFlags=local.buttons&PointerButtons;local.buttons|=machine->usbPointerFlags?machine->usbPointerFlags():0;}else local.buttons|=ps2PointerFlags;}
        if(p)*p=local;return k;
    }return 0;
}
int graphicalInputReady() {return inputReady() || clockDue() || desktopDirty || monitorRefresh(false);}
void line(const char* prefix,const char* info) {
    machine->log(prefix); machine->log(info); machine->log("\r\n");
}
Code load(Id id) { return machine->load(*files,id); }
bool composeScene(const user::DisplayRequest& snapshot,user::DisplayResponse& reply) {
    // Lazy start at the first real retained repaint. Direct/low-memory modes
    // allocate neither a service stack nor an image.
    if(!displayAttempted) {
        displayAttempted=true;
        if(!load(Id::DisplayServer)) {
            machine->log("DISPLAY SERVER UNAVAILABLE - KERNEL FALLBACK\r\n");
            return false;
        }
    }
    return machine->tasks->compose(snapshot,reply);
}
bool decideWindow(const user::WmRequest& snapshot,user::WmResponse& reply) {
    if(!wmAttempted){
        wmAttempted=true;
        if(!load(Id::WindowManager)){
            machine->log("WINDOW MANAGER UNAVAILABLE - KERNEL FALLBACK\r\n");return false;
        }
    }
    return machine->tasks->windowPolicy(snapshot,reply);
}
driver::Manager driverManager;
uint32_t startingDevice=0,networkDevice=0;
Id startingModule{};
int claimDriverDma(uint32_t base,uint32_t bytes){
    return startingDevice&&machine->claimDma&&machine->claimDma(startingModule,startingDevice,base,bytes);
}
int mapDriverMmio(uint32_t base,uint32_t bytes){return startingDevice&&machine->mapOwnedMmio&&machine->mapOwnedMmio(startingDevice,base,bytes);}
driver::Attempt activateDriver(const driver::Spec& spec,uint32_t deviceId) {
    if(spec.flags&driver::BootBuiltin)return machine->bootDriver?machine->bootDriver(spec,deviceId):driver::Attempt{driver::NoDevice,user::NoPeer};
    if(spec.kind==device::Usb&&!machine->usbHost)return {driver::NoDevice,user::NoPeer};
    if((spec.flags&driver::PciMatch)&&machine->driverResources&&!machine->driverResources(spec,deviceId))
        return {driver::PendingResources,user::Busy};
    const auto address=load(spec.id);
    if(!address){
        const auto rc=machine->loadStatus?machine->loadStatus():user::Unavailable;
        return {rc==user::NoPeer?driver::MissingImage:rc==user::InvalidImage?driver::InvalidImage:driver::LoadFailed,rc};
    }
    Devices next=devices;
    // Preserve the original driver table size for existing drivers and
    // portable applications. The USB extension negotiates its own ABI.
    next.usb=spec.kind==device::Usb?machine->usbHost:nullptr;
    next.firmwareDisplay=spec.kind==device::Display?machine->firmwareDisplay:nullptr;
    next.bytes=next.firmwareDisplay?sizeof(Devices):next.usb?OS_DEVICES_USB_BYTES:OS_DEVICES_BASE_BYTES;
    next.pciTarget=(spec.flags&driver::PciMatch)&&deviceId>=device::PciIdBase?deviceId-device::PciIdBase:UINT32_MAX;
    startingDevice=deviceId;startingModule=spec.id;next.claimDma=claimDriverDma;
    if(spec.id==Id::Xhci)next.mapMmio=mapDriverMmio;
    const int rc=reinterpret_cast<DriverStart>(address)(&next);
    startingDevice=0;next.mapMmio=devices.mapMmio;next.claimDma=nullptr;next.usb=nullptr;next.firmwareDisplay=nullptr;next.bytes=OS_DEVICES_BASE_BYTES;
    if(rc!=DRIVER_READY&&spec.kind==device::Usb&&machine->usbDetach&&!machine->usbDetach(deviceId))
        return {driver::InitFailed,user::Unavailable}; // do not release live DMA
    if(rc!=DRIVER_READY&&machine->releaseDma)machine->releaseDma(deviceId);
    if(rc==DRIVER_ABSENT)return {driver::NoDevice,user::NoPeer};
    if(rc!=DRIVER_READY)return {driver::InitFailed,user::Unavailable};
    const bool valid=spec.kind==device::Display?next.display.screen&&next.display.glyph:
        spec.kind==device::Keyboard?next.input.next!=nullptr:
        spec.kind==device::Audio?next.sound.tone!=nullptr:
        spec.kind==device::Network?next.ethernet.link&&next.ethernet.send&&next.ethernet.receive&&next.stopNetwork:spec.kind==device::Usb?machine->usbBound&&machine->usbBound(deviceId):true;
    if(!valid){
        if(spec.kind==device::Network&&next.stopNetwork)next.stopNetwork();
        if(machine->releaseDma)machine->releaseDma(deviceId);
        return {driver::InitFailed,user::Unavailable};
    }
    if(spec.kind==device::Network)networkDevice=deviceId;
    devices=next;return {driver::Loaded,user::Ok};
}
bool bootDrivers(){
    driver::Policy policy;
    Path p;Path::parse(driver::PathName,p);
    char data[driver::ConfigCapacity];size_t n=0;
    const bool loaded=files->read(p,data,sizeof data,n)==Error::ok&&driver::parse(data,unsigned(n),policy);
    driverManager.reset(policy,!loaded);
    machine->log(loaded?"DRIVER CONFIG LOAD OK\r\n":"DRIVER CONFIG DEFAULTS\r\n");
    return driverManager.boot(
        [](const driver::Spec& spec){return machine->matchDriver?machine->matchDriver(spec):spec.flags&driver::PciMatch?0u:spec.target;},
        activateDriver,
        [](const driver::Record& r){
            if(machine->driverStatus)machine->driverStatus(r,devices.input.mouse!=0);
            line(r.state==driver::Loaded?"DRIVER ":r.state==driver::NoDevice?"ABSENT ":r.state==driver::Disabled?"DRIVER DISABLED ":"DRIVER ERROR ",module::filename(Id(r.id)));
        },machine->matchDriver!=nullptr,machine->usbHost&&machine->pollUsbInput&&machine->usbInputReady);
}
bool renderManagedPanel(Bar& bar) {
    return services && services->panel && services->panel(services,bar)==-1;
}
void closeGraphics(bool releasePanel=true) {
#ifdef OS_KERNEL_GUI
    drag::clear();
#endif
    gui_backend_panel(nullptr);
    gui_backend_desktop(nullptr,false);
    gui_backend_desktop_launch(nullptr);
    desktopClicks.reset();desktopFocused=desktopAll=false;desktopDirty=false;associationIconsDirty=false;
    if(releasePanel) {
        gui_backend_window_manager(nullptr);
        if(wmAttempted && machine->tasks && machine->tasks->stopWm)machine->tasks->stopWm();
        wmAttempted=false;
        gui_backend_composer(nullptr);
        if(displayAttempted && machine->tasks && machine->tasks->stopDisplay)machine->tasks->stopDisplay();
        displayAttempted=false;
    }
    if(releasePanel && machine->tasks && services->panel) {
        machine->tasks->stopPanel();services->panel=nullptr;
    }
    if (!current->mode.width) return;
    devices.display.cursor(-1,-1);
    devices.display.end();
    current->mode={};
    machine->log("GRAPHICS END\r\n");
}
void openWindow(Action action) {
    auto& display=devices.display;
    desktop::WindowLayout window(current->mode);
    viewport=window.view;
    Bar bar{current->mode,0,current->prefs.accent,-1,-1,action};
    services->panel(services,bar);
    display.console(&viewport,1);
}
int clamp(int n,int max) {return n<0 ? 0 : n>=max ? max-1 : n;}
int readInput(Pointer* pointer) {
    machine->beforeInput();
    if(!machine->interrupts || !machine->interrupts->wait ||
       ((!devices.input.poll||!devices.input.ready)&&!machine->pollUsbInput))return devices.input.next?devices.input.next(pointer):0;
    for(;;) {
        updateClock(true);
        if(current->mode.width && services && services->tasks &&
           gui_backend_take_refresh(services->tasks->windowOwner?services->tasks->windowOwner():services->tasks->current()))return K_WINDOW_REFRESH;
        if(desktopDirty){desktopDirty=false;return K_F5;}
        if(int key=mergedInput(pointer))return key;
        if(monitorRefresh(true))return K_TASK_REFRESH;
        machine->interrupts->wait(graphicalInputReady);
    }
}
void pointerPosition(Pointer& p) {
    current->pointerX=clamp(current->pointerX+p.dx*int(current->prefs.pointerSpeed),int(current->mode.width));
    current->pointerY=clamp(current->pointerY+p.dy*int(current->prefs.pointerSpeed),int(current->mode.height));
    p.x=current->pointerX; p.y=current->pointerY;
    p.pressed=(p.buttons&PointerButtons)&~buttons;
    buttons=p.buttons&PointerButtons;
    p.column=p.row=-1;
}
int nextEvent(Pointer* pointer) {
    auto& d=devices.display;
    if (!current->mode.width) {
        return readInput(pointer);
    }
    for (;;) {
        refreshAssociationDesktop();
        const auto pid=services->tasks?(services->tasks->windowOwner?services->tasks->windowOwner():services->tasks->current()):0;
        const auto* gui=services->gui;
        const bool managed=pid && gui && gui->owns(pid);
        if(managed) {
            if(monitorRefresh(true))return K_TASK_REFRESH;
            if(gui_backend_take_refresh(pid))return K_WINDOW_REFRESH;
            if(!gui->focused(pid)){services->tasks->waitWindow();continue;}
            if(machine->tasks->pendingInput)if(int queued=machine->tasks->pendingInput(pointer)){d.cursor(-1,-1);return queued;}
            Pointer pending{}; int event=gui->pending(pid,&pending);
            if(event){d.cursor(-1,-1);if(pointer)*pointer=pending;return event;}
        }
        d.cursor(-1,-1);
        d.present();
        if (services->mouse) d.cursor(current->pointerX,current->pointerY);
        Pointer p{};
        int k=readInput(&p);if(k==K_SCROLL_UP||k==K_SCROLL_DOWN){p.x=current->pointerX;p.y=current->pointerY;if(pointer)*pointer=p;}
        if(k==K_WINDOW_REFRESH)return k;
#ifdef OS_KERNEL_GUI
        if(k!=K_POINTER && drag::input(k,p,managed)<0)continue;
#endif
        if (k==K_POINTER) {
            pointerPosition(p);
#ifdef OS_KERNEL_GUI
            // A drop can raise a covered window and blit its entire frame
            // inside drag::input, before normal GUI event routing hides the
            // software cursor. raster_blit rejects a visible cursor.
            if(!(p.buttons&1))d.cursor(-1,-1);
            const int dragEvent=drag::input(k,p,managed);
            if(dragEvent<0)continue;
            if(dragEvent==K_DROP){if(pointer)*pointer=p;return K_DROP;}
#endif
            if (!managed && foreground!=Action::Shell && !native) {
                if (p.pressed&1) {
                    Bar bar{current->mode,0,current->prefs.accent,p.x,p.y,foreground};
                    if (services->panel(services,bar)==0) {
                        d.cursor(-1,-1);
                        return K_ESC;
                    }
                }
                if (p.x>=viewport.x && p.y>=viewport.y &&
                    p.x<viewport.x+viewport.columns*viewport.cellWidth &&
                    p.y<viewport.y+viewport.rows*viewport.cellHeight) {
                    p.column=viewport.firstColumn+(p.x-viewport.x)/viewport.cellWidth;
                    p.row=viewport.firstRow+(p.y-viewport.y)/viewport.cellHeight;
                }
            }
            if (!pointer) continue;
            *pointer=p;
        } else if (!managed && foreground!=Action::Shell && !native && (k==K_F11 || k==K_F12)) {
            if (k==K_F11) viewport.firstColumn=desktop::pageOffset(viewport.firstColumn,viewport.columns,80);
            else viewport.firstRow=desktop::pageOffset(viewport.firstRow,viewport.rows,25);
            d.cursor(-1,-1);
            d.console(&viewport,0);
            continue;
        } else if (foreground!=Action::Shell && k==K_F9) k=K_ESC;
        d.cursor(-1,-1);
        if(managed) {
            if(k==K_F10 && gui->count()>1)k=K_ESC;
            if(!gui->route(pid,k,&p))continue;
        }
        return k;
    }
}
Storage storage() {
    return {
        [](){ return files->mountedMask(); },
        [](char drive,Space& s){ return files->space(drive,s); },
        [](const Path& p,Visitor fn,void* ctx){
            return files->list(p,fn,ctx);
        },
        [](const Path& p){ return systemPath(p) ? Error::denied : fileChanged(p,files->mkdir(p)); },
        [](const Path& p,void* b,size_t n,size_t& got,FileSize offset){
            return files->read(p,b,n,got,offset);
        },
        [](const Path& p,Entry& entry){ return files->stat(p,entry); },
        [](const Path& a,const Path& b,Replace r,Error* primary){
            return systemPath(b) ? Error::denied : fileChanged(b,files->copy(a,b,r,primary));
        },
        [](const Path& p,const void* b,size_t n,Error* primary){
            return systemPath(p) ? Error::denied : fileChanged(p,files->save(p,b,n,primary));
        }, message,
        [](const Path& p,const void* b,size_t n) {
            return systemPath(p) ? Error::denied : fileChanged(p,files->create(p,b,n));
        },
        [](const Path& p) {
            if (systemPath(p) || p.root()) return Error::denied;
            Entry e{}; const auto rc=files->stat(p,e);
            if (rc!=Error::ok) return rc;
            if (e.readOnly || e.hidden || e.system) return Error::denied;
            return fileChanged(p,files->remove(p));
        }
    };
}
void paintDesktopFallback() {
    // Used only when a retained screen capture is not available. Keep the
    // direct low-memory renderer consistent with the Ring 3 desktop.
    desktop::Layout l(current->mode);
    desktop::scene(devices.display,l,current->prefs.accent,*desktopItems);
}
void paintDesktopLabels() {
    desktop::refreshLabels(devices.display,desktop::Layout(current->mode),current->prefs.accent,*desktopItems);
}
bool launchDesktopItem(int key,const Pointer* pointer,bool background) {
    if(!machine->tasks || !machine->tasks->launchDesktop || !desktopItems || desktopItems->error!=Error::ok)return false;
    desktop::Layout l(current->mode);auto& items=*desktopItems;
    const unsigned page=desktop::pageSize(l),visible=items.count-items.top<page?items.count-items.top:page;
    const unsigned full=(1u<<visible)-1;
    auto paint=[&](){gui_backend_desktop_update(paintDesktopLabels,{},{});};
    auto reset=[&](){items.explicitSelection=true;items.selectionMask=0;desktopAll=false;desktopAnchor=~0u;desktopRevision=changes.revision;};
    auto valid=[&](){return !changes.changed(desktopRevision,1u<<2);};
    auto launchMenu=[&](uint32_t command,int x,int y){
        Session s{};s.mode=current->mode;s.prefs=current->prefs;s.caller=Action::Shell;
        Path::parse(desktop::Folder,s.browser.directory);
        s.desktop={desktopRevision,items.top,items.selectionMask,desktopAll?1u:0u,command};
        if(!desktopAll && items.selectionMask && !(items.selectionMask&(items.selectionMask-1))){
            for(unsigned i=0;i<visible;++i)if(items.selectionMask&(1u<<i)){desktop::itemPath(items.rows[i].name,s.browser.selected);break;}
        }
        if(command==K_DROP){
            for(unsigned i=0;i<visible;++i)if(items.rows[i].directory && desktop::itemRect(l,i).contains(x,y)){
                desktop::itemPath(items.rows[i].name,s.browser.directory);break;
            }
        }
        s.notice=desktop::ContextNotice;s.filesWindow.normal={x,y,280,210};
        const auto rc=machine->tasks->launchDesktop(command==K_START?Id::AppManager:Id::Manager,s);
        if(rc!=user::Ok)gui_backend_launch_notice(user::apiError(rc));
        // The transient client owns its command, but desktop focus survives it.
    };
    if(key==K_START && pointer && background){
        if(machine->tasks->dismissApplications&&machine->tasks->dismissApplications())return true;
        launchMenu(K_START,0,l.barY-210);return true;
    }
    if(key==K_DROP && pointer && background){launchMenu(K_DROP,pointer->x,pointer->y);return true;}
    if(key!=K_POINTER || !pointer){
        desktopClicks.reset();
        if(key==K_F12){desktopFocused=false;return false;}
        if(!desktopFocused)return false;
        if(key==K_SELECT_ALL){reset();desktopAll=true;items.selectionMask=full;paint();return true;}
        if(key==K_COPY || key==K_CUT || key==K_PASTE || key==K_DELETE || key==K_DELETE_PERMANENT || key==K_F2 || key==K_UNDO || key==K_REDO || key=='b' || key=='B'){
            if(key!=K_PASTE && key!=K_UNDO && key!=K_REDO && key!='b' && key!='B' && (!valid() || (!desktopAll && !items.selectionMask))){
                reset();paint();gui_backend_launch_notice("Select desktop items again");return true;
            }
            launchMenu(unsigned(key),current->pointerX,current->pointerY);return true;
        }
        return false;
    }
    const auto& click=*pointer;
    desktopClicks.observe(click);
    if(!(click.pressed&3))return false;
    if(!background){desktopClicks.reset();desktopFocused=false;return false;}
    desktopFocused=true;
    if(!items.explicitSelection || !valid()){
        reset();if(items.count && items.cursor>=items.top && items.cursor-items.top<visible){
            desktopAnchor=items.cursor-items.top;items.selectionMask=1u<<desktopAnchor;
        }
    }
    unsigned hit=visible;
    for(unsigned i=0;i<visible;++i)if(desktop::itemRect(l,i).contains(click.x,click.y)){hit=i;break;}
    if(click.pressed&2){
        desktopClicks.reset();
        if(hit==visible)reset();
        else if(!(items.selectionMask&(1u<<hit))){reset();items.selectionMask=1u<<hit;desktopAnchor=hit;items.cursor=items.top+hit;}
        paint();launchMenu(0,click.x,click.y);return true;
    }
    if(hit==visible){reset();desktopClicks.reset();paint();return true;}
    items.cursor=items.top+hit;
#ifdef OS_KERNEL_GUI
    const bool group=(items.selectionMask&(1u<<hit)) && (desktopAll || (items.selectionMask&(items.selectionMask-1)));
    if(click.pressed&1){
        // Snapshot selected paths; never substitute only the visible subset of Select All.
        const unsigned limit=group&&desktopAll?items.count:visible;
        const uint32_t capacity=limit>clipboard::MaxBytes/PathCapacity?clipboard::MaxBytes:limit*PathCapacity;
        auto* packed=capacity?static_cast<char*>(x86::allocate(capacity,memory::Owner::Kernel)):nullptr;
        if(packed){
            struct Pack {char* data;uint32_t cap,bytes,items;bool ok;} pack{packed,capacity,0,0,true};
            auto add=[](Pack& a,const char* name){
                Path p;if(desktop::itemPath(name,p)!=Error::ok){a.ok=false;return false;}
                const auto n=uint32_t(strlen(p.text())+1);
                if(n>a.cap-a.bytes || a.items==clipboard::MaxItems){a.ok=false;return false;}
                memcpy(a.data+a.bytes,p.text(),n);a.bytes+=n;++a.items;return true;
            };
            if(group && desktopAll){
                if(machine->tasks->storageBusy && machine->tasks->storageBusy())pack.ok=false;
                else {
                    Path folder;Path::parse(desktop::Folder,folder);
                    struct Scan{Pack* pack;decltype(add)* append;} scan{&pack,&add};
                    if(services->fs.list(folder,[](void* v,const Entry& entry){auto& s=*static_cast<Scan*>(v);return (*s.append)(*s.pack,entry.name);},&scan)!=Error::ok)pack.ok=false;
                }
            }else for(unsigned i=0;i<visible;++i)if(group?(items.selectionMask&(1u<<i)):i==hit)if(!add(pack,items.rows[i].name))break;
            if(pack.ok)drag::begin(drag::Desktop,pack.data,pack.bytes,pack.items,click.x,click.y);
            x86::release(packed,memory::Owner::Kernel);
        }
    }
#endif
    if(click.buttons&PointerShift){
        desktopClicks.reset();const auto anchor=desktopAnchor<visible?desktopAnchor:hit;reset();desktopAnchor=anchor;
        const auto first=anchor<hit?anchor:hit,last=anchor>hit?anchor:hit;
        for(unsigned i=first;i<=last;++i)items.selectionMask|=1u<<i;
        paint();return true;
    }
    if(click.buttons&PointerCtrl){
        desktopClicks.reset();items.selectionMask^=1u<<hit;desktopAnchor=hit;paint();return true;
    }
    InterruptStats stats{};if(services->interruptStats)services->interruptStats(&stats);
    const bool open=desktopClicks.press(items.top+hit,click,stats.ticks);
    #ifdef OS_KERNEL_GUI
    if(!group || open)
#endif
    {reset();desktopAnchor=hit;items.selectionMask=1u<<hit;}
    paint();
    if(!open)return true;
    desktopFocused=false;machine->log("DESKTOP DOUBLE CLICK\r\n");
    Session s{};s.mode=current->mode;s.prefs=current->prefs;s.caller=Action::Shell;
    Path p;Action action{};
    if(desktop::itemPath(items.rows[hit].name,p)!=Error::ok || openDesktopItem(services->fs,s,p,false,action)!=Error::ok)return true;
    Id id=action==Action::Files?Id::Manager:action==Action::Edit?Id::Editor:Id::Settings;
    const auto rc=machine->tasks->launchDesktop(id,s);
    if(rc!=user::Ok){line("APP LAUNCH FAILED ",user::apiError(rc));gui_backend_launch_notice(user::apiError(rc));devices.display.present();}
    return true;
}
bool syncDisks() {
    bool clean=true;
    const uint32_t mounted=files->mountedMask();
    for (unsigned i=0;i<26;++i) if (mounted&(uint32_t(1)<<i)) {
        char prefix[]="SYNC X ";
        prefix[5]=char('A'+i);
        const Error e=files->sync(prefix[5]);
        line(prefix,message(e));
        if (e!=Error::ok) clean=false;
    }
    return clean;
}
bool mount(Files& fs,char drive,Volume& disk) {
    Error e=fs.mount(drive,disk);
    Space space{};
    const Error query=e==Error::ok ? fs.space(drive,space) : e;
    char prefix[]="MOUNT X ";
    prefix[6]=drive;
    line(prefix,query==Error::ok ? space.type : message(query));
    if(e==Error::ok && fs.recoveryPending(drive))line("FS RECOVERY REQUIRED ",prefix);
    return e==Error::ok;
}
}

void os::stopDriverHardware(){
    const auto stop=devices.stopNetwork;
    devices.stopNetwork=nullptr;devices.ethernet={};
    if(stop)stop();
    if(networkDevice&&machine->releaseDma)machine->releaseDma(networkDevice);
    networkDevice=0;
}
void os::disconnectDriver(uint32_t id){
    driverManager.disconnect(id,[](const driver::Spec& s){if(s.kind==device::Network)stopDriverHardware();},
        [](const driver::Record& r){
            if(services&&r.kind==device::Network)services->link=nullptr;
            line("PNP DRIVER DETACHED ",module::filename(Id(r.id)));
        });
}
void os::reconcileDrivers(bool allowStart){
    if(!machine||!services||!machine->matchDriver||!machine->driverResources)return;
    driverManager.reconcile(machine->matchDriver,machine->driverResources,activateDriver,
        [](const driver::Record& r){
            if(machine->driverStatus)machine->driverStatus(r,devices.input.mouse!=0);
            if(r.kind==device::Network)services->link=devices.ethernet.link;
            line(r.state==driver::Loaded?"PNP DRIVER READY ":r.state==driver::PendingResources?"PNP DRIVER WAIT RESOURCES ":
                r.state==driver::Disabled?"PNP DRIVER DISABLED ":"PNP DRIVER ERROR ",module::filename(Id(r.id)));
        },allowStart);
}
uint32_t os::panelClock() {return clockValue;}
Error os::mountRemovable(char d,Volume& v){
    if(!files)return Error::missingDrive;
    const auto e=files->mount(d,v,true);if(e==Error::ok){publishFileChange(d);if(current&&current->mode.width)gui_backend_file_changed();}return e;
}
uint32_t os::removableDriveMask(){return files?files->removableMask():0;}
Error os::detachRemovable(char d){
    if(!files)return Error::missingDrive;
    const auto e=files->detach(d);if(e==Error::ok){publishFileChange(d);if(current&&current->mode.width)gui_backend_file_changed();}return e;
}
uint32_t os::fileRevision(){return changes.revision;}
uint32_t os::fileChangesSince(uint32_t since,uint32_t mask){return changes.changed(since,mask);}
bool os::tryFileWatchSnapshot(uint32_t since,uint32_t mask,user::FileWatchResult& out){
#ifdef OS_KERNEL_GUI
    x86::TrySpinGuard guard(changesLock);if(!guard)return false;
#endif
    out={changes.revision,changes.changed(since,mask)};return true;
}
bool os::windowInputReady() {return inputReady() || clockDue();}
void os::desktopSelection(unsigned cursor) {
    if(!desktopItems || !current->mode.width)return;
    if(machine->tasks && machine->tasks->storageBusy && machine->tasks->storageBusy()){
        associationIconsDirty=true;return;
    }
    if(machine->tasks && machine->tasks->critical)machine->tasks->critical(true);
    desktopClicks.reset();desktopDirty=false;
    const unsigned page=desktop::pageSize(desktop::Layout(current->mode));
    desktopItems->cursor=cursor;desktopItems->top=(cursor/page)*page;desktopItems->explicitSelection=false;desktopItems->selectionMask=0;desktopAll=false;desktopAnchor=~0u;desktopRevision=changes.revision;
    icons::scanGraphic(services->fs,*desktopItems,page,os::resolveAssociation);
    if(machine->tasks && machine->tasks->critical)machine->tasks->critical(false);
}
void os::windowCursor(bool show) {
    if (services->mouse) devices.display.cursor(show?current->pointerX:-1,show?current->pointerY:-1);
}
// Called only from the scheduler stack while a Ring 3 window owns focus.
int os::pollWindowInput(uint32_t pid,Pointer& p) {
    refreshAssociationDesktop();
    updateClock(true);
    const auto* gui=services->gui;
    if (int k=gui->pending(pid,&p)) return k;
    int k=mergedInput(&p);
    if (!k) return 0;
    if (k==K_POINTER) pointerPosition(p); else if(k==K_SCROLL_UP||k==K_SCROLL_DOWN){p.x=current->pointerX;p.y=current->pointerY;}
#ifdef OS_KERNEL_GUI
    if(drag::input(k,p,true)<0)return -1;
#endif
    if (k==K_F9 || (k==K_F10 && gui->count()>1)) k=K_ESC;
    return gui->route(pid,k,&p)?k:-1;
}

unsigned os::uiProfile(){
    const bool graphic=current && current->mode.width && current->mode.format==PIXEL_XRGB8888;
    return (uiBoot?user::UiBootEnhanced:0u) | (uiNext?user::UiNextEnhanced:0u) |
        (graphic && uiBoot && !uiFailed?user::UiRendering:0u) | (uiFailed?user::UiFailed:0u);
}
void os::uiFallback(const char* reason){
    if(!uiBoot || uiFailed)return;
    uiFailed=true;
    line("UIFX FALLBACK BASIC ",reason);
}
bool os::selectUiProfile(unsigned next){
    if(!current || next>1)return false;
    const unsigned previous=uiNext;
    uiNext=next;
    if(persistPreferences(current->prefs,true))return true;
    // A failed request must not turn into an implicit success on leaving Settings.
    uiNext=previous;
    return false;
}
unsigned os::themeState(){
    return current ? current->prefs.theme | (current->prefs.startupTheme<<1) : 0;
}
void os::refreshTheme(){
    if(!current)return;
    theme::select(current->prefs.theme);
    if(!current->mode.width || !services || !services->gui)return;
    windowCursor(false);
    gui_backend_theme_changed(paintDesktopFallback);
    devices.display.present();
    windowCursor(true);
}
bool os::preferencesSaveFailed(){return configurationFailed;}
unsigned os::taskRefreshTicks(){return refreshMs/10;}
static char loadedCatalog[os::app::config::CatalogCapacity];
const char* os::settingsCatalog(){return loadedCatalog;}
driver::Catalog os::driverCatalog(){return driverManager.catalog();}
bool os::driverRecord(uint32_t index,driver::Record& out){return driverManager.read(index,out);}
uint32_t os::configureDriver(const driver::SetRequest& q){
    return driverManager.change(q,[](const driver::Policy& p){
        Path path;Path::parse(driver::PathName,path);char data[driver::ConfigCapacity];
        const auto n=driver::encode(p,data);
        auto rc=files->save(path,data,n);
        if(rc==Error::notFound)rc=files->create(path,data,n);
        if(rc==Error::ok)rc=files->sync('C');
        notifyFileChange(path,rc);
        machine->log(rc==Error::ok?"DRIVER CONFIG SAVED\r\n":"DRIVER CONFIG SAVE FAILED\r\n");
        return rc==Error::ok?user::Ok:user::Unavailable;
    });
}
static user::AssociationSnapshot associationState{};
static user::AppRegistrySnapshot appRegistryState{};
const user::AppRegistrySnapshot& os::appRegistrySnapshot(){return appRegistryState;}
uint32_t os::saveAppRegistry(const user::AppRegistrySnapshot& next){
    if(next.revision!=appRegistryState.revision)return user::Busy;
    if(next.text[user::AppRegistryCapacity-1]||!app::registry::valid(next.text))return user::BadArgument;
    Path p;Path::parse(app::registry::ConfigPath,p);
    auto rc=files->save(p,next.text,strlen(next.text));
    if(rc==Error::notFound)rc=files->create(p,next.text,strlen(next.text));
    if(rc==Error::ok)rc=files->sync('C');
    notifyFileChange(p,rc);
    if(rc!=Error::ok)return user::Unavailable;
    appRegistryState=next;++appRegistryState.revision;
    machine->log("APP REGISTRY SAVE OK\r\n");return user::Ok;
}
static app::associations::Catalog associationIndex{};
const user::AssociationSnapshot& os::associationSnapshot(){return associationState;}
bool os::resolveAssociation(const char* name,Path& target){return associationIndex.lookup(associationState.text,name,target);}
uint32_t os::saveAssociations(const user::AssociationSnapshot& next){
    if(next.revision!=associationState.revision)return user::Busy;
    app::associations::Catalog index;
    if(next.text[user::AssociationCapacity-1] || !index.parse(next.text))return user::BadArgument;
    Path p;Path::parse(app::associations::ConfigPath,p);
    auto rc=files->save(p,next.text,strlen(next.text));
    if(rc==Error::notFound)rc=files->create(p,next.text,strlen(next.text));
    if(rc==Error::ok)rc=files->sync('C');
    if(rc!=Error::ok){notifyFileChange(p,rc);line("ASSOCIATION SAVE ",message(rc));return user::Unavailable;}
    publishFileChange(p.drive());
    associationState=next;++associationState.revision;associationIndex=index;
    // Publish the new metadata once after a durable commit. The shell's
    // retained desktop is rebuilt, and each open file list refreshes when
    // it next receives input/focus, without scanning on every repaint.
    if(current && current->mode.width){
        associationIconsDirty=true;
        app::gui_backend_refresh();
    }
    machine->log("ASSOCIATION SAVE OK\r\n");return user::Ok;
}
Error os::openDesktopItem(const app::Storage& fs,app::Session& s,const Path& p,bool text,app::Action& action){
    const auto rc=app::desktop::openItem(fs,s,p,text,action);
    if(rc!=Error::ok)return rc;
    s.openAssociated=false;
    if(action!=app::Action::Edit || !s.browser.selected.drive())return rc;
    Path target;
    const Path selected=s.browser.selected;
    if(app::file_open::portable(selected)||app::file_open::installed(selected)==Id::Search)target=selected;
    else if(!resolveAssociation(selected.name(),target)){
        if(text || !s.mode.width || app::file_open::extension(selected.name(),".LIB") || app::file_open::extension(selected.name(),".DRV"))return Error::invalid;
    }
    if(app::file_open::same(target.text(),app::associations::Editor))return rc;
    if(text || !s.mode.width)return Error::invalid;
    if(selected.child("..",s.browser.directory)!=Error::ok)return Error::invalid;
    s.browser.cursor=0;s.openAssociated=true;action=app::Action::Files;return Error::ok;
}
bool os::sameOpenFile(const Path& a,const Path& b){bool same=false;return files && files->sameFile(a,b,same)==Error::ok && same;}
Files* os::kernelFiles(){return files;}
Error os::publishConcurrentFileChange(const Path& p,Error rc){return fileChanged(p,rc);}
Error os::documentVersion(const Path& p,FileVersion& v){return files->version(p,v);}
Error os::documentReadVersion(const Path& p,void* b,size_t n,size_t& got,FileVersion& v){return files->readVersion(p,b,n,got,v);}
Error os::documentSaveVersion(const Path& p,const void* b,size_t n,const FileVersion* expected,FileVersion& v,Error* primary){
    return app::systemPath(p)?Error::denied:fileChanged(p,files->saveVersion(p,b,n,expected,v,primary));
}
Error os::documentSameFile(const Path& a,const Path& b,bool& same){return files->sameFile(a,b,same);}
Error os::fileMutation(const Path& a,const Path* b,bool directory,FileSize size,MutationIntent intent){
    if(app::systemPath(a) || app::desktop::same(a.text(),app::desktop::Folder) || (b && app::systemPath(*b)))return Error::denied;
    if(intent==MutationIntent::Trash&&(!b||app::recyclePath(a)||!app::recyclePath(*b)))return Error::denied;
    if(intent==MutationIntent::Restore&&(!b||!app::recyclePath(a)||app::recyclePath(*b)))return Error::denied;
    if(intent==MutationIntent::Purge&&(b||!app::recyclePath(a)))return Error::denied;
    const auto rc=files->mutate(a,b,directory,size,intent);
    if(rc==Error::ok || rc==Error::io || rc==Error::recovery){fileChanged(a,rc);if(b)fileChanged(*b,rc);}
    return rc;
}
Error os::fileTransfer(const Path& a,const Path& b,TransferPhase phase,bool move,bool replace,TransferState& state){
    if(app::systemPath(b) || (move && app::systemPath(a)))return Error::denied;
    const auto e=files->fileTransfer(a,b,phase,move,replace,state);
    if(phase==TransferPhase::Commit && state.committed){fileChanged(b,Error::ok);if(move)fileChanged(a,Error::ok);}
    else if(phase==TransferPhase::Commit && (e==Error::io || e==Error::recovery))notifyFileChange(b,e);
    if(phase==TransferPhase::RemoveEmptyDir)fileChanged(a,e);
    return e;
}

bool os::persistPreferences(const app::Preferences& p,bool retry) {
    if(splitConfiguration){
        using namespace config;
        unsigned changedParts=0;
        if(p.videoMode!=attemptedPrefs.videoMode)changedParts|=1u<<DisplayPart;
        if(p.pointerSpeed!=attemptedPrefs.pointerSpeed)changedParts|=1u<<MousePart;
        if(uiAttempted!=uiNext || p.accent!=attemptedPrefs.accent || p.startupGraphics!=attemptedPrefs.startupGraphics || p.startupTheme!=attemptedPrefs.startupTheme)changedParts|=1u<<OtherPart;
        const unsigned mask=changedParts|(retry?pendingConfig:0);attemptedPrefs=p;uiAttempted=uiNext;
        for(unsigned i=0;i<PartCount;++i)if(mask&(1u<<i)){
            char data[128];const auto bytes=encodePart(Part(i),p,devices.display,data,uiNext);
            Path path;Path::parse(paths[i],path);
            Error e=files->save(path,data,bytes);
            if(e==Error::notFound)e=files->create(path,data,bytes);
            if(e==Error::ok)e=files->sync('C');
            notifyFileChange(path,e);
            if(e==Error::ok)pendingConfig&=~(1u<<i);else pendingConfig|=1u<<i;
            line("SETTINGS SAVE ",e==Error::ok?"OK":message(e));
            line("SETTINGS CONFIG WRITE ",names[i]);
        }
        configurationFailed=pendingConfig!=0;return !configurationFailed;
    }
    if(uiAttempted==uiNext && config::same(p,attemptedPrefs) && !(retry && configurationFailed))return !configurationFailed;
    attemptedPrefs=p;uiAttempted=uiNext;
    Path path;Path::parse(config::PathName,path);
    char data[config::Capacity];auto bytes=config::encode(p,devices.display,data,uiNext);
    const auto suffix=strlen(loadedCatalog);
    memcpy(data+bytes,loadedCatalog,suffix);bytes+=unsigned(suffix);
    Error e=files->save(path,data,bytes);
    if(e==Error::notFound) {
        Path folder;Path::parse(config::Directory,folder);
        e=files->mkdir(folder);
        if(e==Error::ok || e==Error::exists)e=files->create(path,data,bytes);
    }
    if(e==Error::ok)e=files->sync('C');
    notifyFileChange(path,e);
    configurationFailed=e!=Error::ok;
    line("SETTINGS SAVE ",configurationFailed?message(e):"OK");
    return !configurationFailed;
}

int os::runSession(const Platform& platform,const DriveMount* mounts,size_t count) {
#ifdef OS_KERNEL_GUI
    window::Table windowRegistry{};gui_backend_window_table(&windowRegistry);
#endif
    using namespace os;
    using namespace os::app;
    using module::Id;
    machine=&platform;
    devices={};ps2PointerFlags=0;usbFirst=true;
    services=nullptr;
    Files fs;
    files=&fs;
    for (size_t i=0;i<count;++i)
        if (mounts[i].volume) mount(fs,mounts[i].letter,*mounts[i].volume);
    if (!(fs.mountedMask()&(uint32_t(1)<<('C'-'A')))) {files=nullptr;return 0;}
    devices.abi=module::Abi;
    devices.bytes=OS_DEVICES_BASE_BYTES;
    devices.videoMemory=platform.videoMemory;
    devices.interrupts=platform.interrupts;
    devices.mapMmio=platform.mapMmio;
    if(!bootDrivers()){files=nullptr;return 0;}
    if(platform.mountedDevices)platform.mountedDevices();
    Services api{module::Abi,sizeof(Services),&devices.display,nextEvent,platform.tasks ? platform.tasks->log : machine->log,storage(),
                 devices.sound.tone,devices.ethernet.link,devices.input.mouse!=0,nullptr,nullptr,nullptr};
    Session session{};
    desktop::Items items{};
    desktopItems=&items;desktopDirty=false;associationIconsDirty=false;
    api.memory=platform.appMemory;
    if (platform.tasks) api.tasks=&platform.tasks->api;
    api.interruptStats=platform.interrupts ? platform.interrupts->stats : nullptr;
    session.prefs=config::defaults();
    uiNext=uiBoot=uiAttempted=0;uiFailed=false;
    {
        Path path;Path::parse(config::PathName,path);
        char data[config::Capacity];size_t got=0;bool fallback=false;unsigned offset=0;
        auto status=fs.read(path,data,sizeof data,got);
        if(status==Error::notFound) {
            Path::parse(config::LegacyPath,path);
            status=fs.read(path,data,sizeof data,got);
        }
        memset(loadedCatalog,0,sizeof loadedCatalog);
        memcpy(loadedCatalog,config::DefaultCatalog,sizeof config::DefaultCatalog);
        splitConfiguration=false;pendingConfig=0;refreshMs=1000;
        if(status==Error::ok && config::catalogueStart(data,unsigned(got),offset)) {
            splitConfiguration=true;
            memset(loadedCatalog,0,sizeof loadedCatalog);memcpy(loadedCatalog,data+offset,got-offset);
            for(unsigned i=0;i<config::PartCount;++i){
                Path::parse(config::paths[i],path);size_t n=0;bool modeFallback=false;
                auto rc=fs.read(path,data,sizeof data,n);
                if(rc!=Error::ok || !config::decodePart(config::Part(i),data,unsigned(n),devices.display,session.prefs,refreshMs,modeFallback,&uiNext))line("SETTINGS CONFIG DEFAULT ",config::names[i]);
                else {line("SETTINGS CONFIG LOAD ",config::names[i]);fallback|=modeFallback;}
            }
            machine->log(fallback?"SETTINGS LOAD MODE FALLBACK\r\n":"SETTINGS LOAD OK\r\n");
        } else if(status==Error::ok && config::decode(data,unsigned(got),devices.display,session.prefs,fallback,&offset,&uiNext)) {
            if(got>offset){memset(loadedCatalog,0,sizeof loadedCatalog);memcpy(loadedCatalog,data+offset,got-offset);}
            machine->log(fallback?"SETTINGS LOAD MODE FALLBACK\r\n":"SETTINGS LOAD OK\r\n");
        }
        else if(status!=Error::notFound)machine->log("SETTINGS LOAD DEFAULTS\r\n");
        theme::select(session.prefs.theme);
        machine->log(session.prefs.theme?"THEME BOOT AURORA\r\n":"THEME BOOT DUSK\r\n");
        uiBoot=uiAttempted=uiNext;
        machine->log(uiBoot?"UI BOOT ENHANCED\r\n":"UI BOOT BASIC\r\n");
        attemptedPrefs=session.prefs;configurationFailed=false;
    }
        {
        Path p;Path::parse(app::associations::ConfigPath,p);
        associationState={};associationState.revision=1;
        size_t n=0;auto rc=fs.read(p,associationState.text,sizeof associationState.text,n);
        if(rc!=Error::ok || n>=sizeof associationState.text || strlen(associationState.text)!=n || !associationIndex.parse(associationState.text)){
            memset(associationState.text,0,sizeof associationState.text);
            memcpy(associationState.text,app::associations::Defaults,sizeof app::associations::Defaults);
            associationIndex.parse(associationState.text);machine->log("ASSOCIATION LOAD DEFAULTS\r\n");
        }else machine->log("ASSOCIATION LOAD OK\r\n");
    }
    {
        Path p;Path::parse(app::registry::ConfigPath,p);appRegistryState={};appRegistryState.revision=1;
        size_t n=0;auto rc=fs.read(p,appRegistryState.text,sizeof appRegistryState.text,n);
        if(rc!=Error::ok||n>=sizeof appRegistryState.text||strlen(appRegistryState.text)!=n||!app::registry::valid(appRegistryState.text)){
            memset(appRegistryState.text,0,sizeof appRegistryState.text);memcpy(appRegistryState.text,app::registry::Defaults,sizeof app::registry::Defaults);
            machine->log("APP REGISTRY LOAD DEFAULTS\r\n");
        }else machine->log("APP REGISTRY LOAD OK\r\n");
    }
    current=&session;
    services=&api;
    buttons=0;clockValue=clockDeadline=0;gui_backend_clock(0);
    OsConio conio{};
    const ConioHost consoleHost{OS_CONIO_ABI,sizeof(ConioHost),
        devices.display.screen,devices.display.glyph,nextEvent};
    const auto console=load(Id::Conio);
    if (!console || !reinterpret_cast<ConioStart>(console)(&consoleHost,&conio) || !conio_valid(&conio)) {
        machine->log("CONIO ERROR\r\n");
        return 0;
    }
    api.conio=&conio;
    machine->log("CONIO READY\r\n");
    OsTui tui{OS_TUI_ABI,sizeof(OsTui)};
    const auto widgets=load(Id::Tui);
    if (!widgets || !reinterpret_cast<TuiStart>(widgets)(&conio,&tui) || !tui_valid(&tui)) {
        machine->log("TUI ERROR\r\n");
        return 0;
    }
    api.tui=&tui;
    machine->log("TUI READY\r\n");
    OsGdi gdi{OS_GDI_ABI,sizeof(OsGdi)};
    OsGui gui{OS_GUI_ABI,sizeof(OsGui)};
    native=false;displayAttempted=false;wmAttempted=false;
    unsigned openedMode=0;
    VideoMode placementMode{};
    Action request=session.prefs.startupGraphics?Action::Shell:Action::Home;
    for (;;) {
        if (request==Action::Text) {
            closeGraphics();
            request=Action::Home;
        }
        if (request==Action::Shutdown) {
            if(configurationFailed)persistPreferences(session.prefs,true);
            // A failed disk may also hold FILES.APP. Keep the retry prompt
            // resident and never resubmit a failed sync without a new F10.
            for (;;) {
                if (syncDisks()) {
                    closeGraphics();
                    if (devices.input.dropped && *devices.input.dropped)
                        machine->log("INPUT queue overflow or data loss\r\n");
                    files=nullptr;return 1;
                }
                if (session.mode.width) {
                    foreground=Action::Shutdown;
                    native=false;
                    openWindow(foreground);
                }
                api.display->screen(0,22,80,0x4f," Flush failed. F10 Retry sync    Esc Return to desktop");
                int key;
                do { key=nextEvent(nullptr); } while (key!=K_F10 && key!=K_ESC);
                if (key==K_ESC) { if(machine->cancelPower)machine->cancelPower();session.notice="Flush failed."; break; }
            }
            request=session.mode.width ? Action::Shell : Action::Home;
        }
        if(request==Action::Files && (session.launchModule==Id::TransferManager || session.launchModule==Id::RecycleBin)){
            session.notice=session.launchModule==Id::RecycleBin?"Open recycle bin":"Open file transfer manager";session.launchModule=Id::Syscall;
        }
        if(request==Action::Files && session.launchModule==Id::Dialog){session.notice=desktop::PropertiesNotice;session.launchModule=Id::Syscall;}
        if(request==Action::Files && session.launchModule==Id::Search){session.notice=search::Notice;session.launchModule=Id::Syscall;}
        const bool launcher=request==Action::Files && session.launchModule==Id::AppManager;
        if(launcher)session.launchModule=Id::Syscall;
        Id id=launcher?Id::AppManager:Id::Manager;
        if (request==Action::Home) id=Id::Home;
        if (request==Action::Launch) {
            id=session.launchModule;
            if (!module::foregroundProgram(id)) { session.notice="Not a foreground program"; request=Action::Home; continue; }
        }
        if (request==Action::Edit) id=Id::Editor;
        if (request==Action::Settings) id=Id::Settings;
        if (request==Action::Shell) {
            if (!api.panel) {
                const auto entry=load(Id::Taskbar);
                if(entry)api.panel=platform.tasks?platform.tasks->panel:reinterpret_cast<PanelMain>(entry);
            }
            const bool supported=api.panel && devices.display.begin && devices.display.end &&
                devices.display.fill && devices.display.text && devices.display.cursor &&
                devices.display.console && devices.display.present;
            if (supported && session.mode.width && openedMode!=session.prefs.videoMode) closeGraphics(false);
            if (supported && !session.mode.width) {
                const unsigned desired=session.prefs.videoMode;
                if (desktop::open(devices.display,session.prefs.videoMode,session.mode)) {
                    openedMode=session.prefs.videoMode;
                    if (placementMode.width!=session.mode.width || placementMode.height!=session.mode.height) {
                        session.filesWindow={};
                        session.editorWindow={};
                        placementMode=session.mode;
                    }
                    clockDeadline=0;clockValue=0;gui_backend_clock(0);updateClock(false);
                    session.pointerX=int(session.mode.width/2);
                    session.pointerY=int(session.mode.height/2);
                    if (desired!=openedMode) machine->log("DISPLAY FALLBACK\r\n");
                    char label[32];
                    desktop::describe(session.mode,label);
                    line("GRAPHICS BEGIN ",label);
                } else session.mode={};
            }
            if (!supported || !session.mode.width) {
                closeGraphics();
                session.notice="Graphics unavailable";
                request=Action::Home;
                id=Id::Home;
            } else id=Id::Desktop;
        }
        // Load the graphics tables on demand, once per session. A missing
        // library leaves the projected console available in the same mode.
        const bool projected=platform.tasks && wantsProjectedWindow(session.mode,id);
        const bool wantsGui=wantsNativeWindow(session.mode,id) || projected || launcher;
        if (wantsGui && !api.gui) {
            if (!api.gdi) {
                auto start=gdi_backend_main;
                if (start && start(api.display,&gdi) && gdi_valid(&gdi)) {
                    api.gdi=&gdi;
                    machine->log("GDI BACKEND READY\r\n");
                }
            }
            if (api.gdi) {
                auto start=gui_backend_main;
                if (start && start(api.gdi,nextEvent,&gui) && gui_valid(&gui)) {
                    api.gui=&gui;
                    if(api.tasks && api.tasks->waitWindow)gui.host(api.tasks->current,api.log);
                    machine->log("GUI BACKEND READY\r\n");
                }
            }
            if (!api.gui) machine->log("GUI CONSOLE FALLBACK\r\n");
        }
        if(wantsGui && api.gui)
            gui_backend_panel(renderManagedPanel);
        if(wantsGui && api.gui && (session.caller==Action::Shell || launcher)) {
            gui_backend_desktop(paintDesktopFallback,true);
            gui_backend_desktop_launch(launchDesktopItem);
        }
        // Only native graphical document sessions need a retained compositor.
        // Text and projected 320x200 modes do not start DISPLAY.APP.
        if(wantsGui && api.gui &&
           platform.tasks && platform.tasks->compose && !displayAttempted) {
            gui_backend_composer(composeScene);
        }
        if(wantsGui && api.gui &&
           platform.tasks && platform.tasks->windowPolicy && !wmAttempted)gui_backend_window_manager(decideWindow);
        const bool fromFiles=(request==Action::Edit || request==Action::Settings || (request==Action::Launch && (id==Id::Syscall || module::settingsProvider(id)))) &&
                             session.caller==Action::Files;
        const auto address=load(id);
        if (!address) {
            if (id==Id::Home) { closeGraphics(); return 0; }
            if (request==Action::Shell) closeGraphics();
            session.notice=platform.loadStatus?user::apiError(platform.loadStatus()):"Cannot load application. See COM1.";
            line("APP LAUNCH FAILED ",session.notice);
            request=module::settingsProvider(id) && session.caller==Action::Settings?Action::Settings:
                    fromFiles ? Action::Files : session.mode.width ? Action::Shell : Action::Home;
            continue;
        }
        foreground=request;
        native=(launcher && api.gui) || nativeWindow(api,session,id) || (projected && api.gui) || (id==Id::Syscall && session.mode.width);
        if (session.mode.width) {
            devices.display.cursor(-1,-1);
            if (request==Action::Shell) devices.display.console(nullptr,0);
            else if (native) {
                devices.display.console(nullptr,0);
                line("WINDOW ",desktop::programName(request));
            }
            else {
                openWindow(request);
                line("WINDOW ",desktop::programName(request));
            }
        }
        conio.reset();
        const auto result=platform.tasks ? platform.tasks->run(&api,session) :
            reinterpret_cast<ProgramMain>(address)(&api,session);
        if(!platform.tasks)persistPreferences(session.prefs);
        if (native && api.gdi) {
            api.gdi->target(SURFACE_SCREEN);
            api.gdi->cursorShape(CURSOR_ARROW);
            // A projected console only paints its own bounds. Remove the larger
            // native frame before a handoff to Settings or the sync prompt.
            if (result==Action::Settings || result==Action::Shutdown) {
                if(!gui_backend_restore_desktop())paintDesktopFallback();
            }
        }
        if (api.tone) api.tone(0);
        if (session.mode.width) devices.display.cursor(-1,-1);
        session.notice=nullptr;
        session.caller=request;
        if (result==Action::Rejected) {
            if (id==Id::Home) { closeGraphics(); return 0; }
            if (request==Action::Shell) closeGraphics();
            session.notice="Application unavailable";
            request=fromFiles ? Action::Files : session.mode.width ? Action::Shell : Action::Home;
        } else request=result;
    }
}



