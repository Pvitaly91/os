#include "apps/device_api.hpp"
#include "apps/driver_api.hpp"
#include "core/api_error.hpp"
#include "apps/document_api.hpp"
#include "apps/settings_api.hpp"
#include "apps/desktop.hpp"
#include "apps/app_icons.hpp"
#include "apps/ui_theme.hpp"

namespace {
using namespace os;
using namespace os::app;
using namespace os::device;

const char* kind(uint32_t k){
    switch(k){
    case Processor:return "Processor";case Memory:return "Memory";case device::Display:return "Display";
    case Keyboard:return "Keyboard";case Mouse:return "Mouse";case Disk:return "Disk";
    case StorageController:return "Storage controller";case Network:return "Network";
    case Audio:return "Audio";case Usb:return "USB controller";case Bridge:return "Bridge";
    case Timer:return "Timer";case InterruptController:return "Interrupt controller";
    case System:return "System";default:return "Other";
    }
}
const char* name(const Record& d){
    if(d.bus==UsbBus){
        switch(d.pciClass>>24){case 9:return "USB hub";case 8:return "USB storage";case 3:return d.kind==Keyboard?"USB keyboard":d.kind==Mouse?"USB mouse":"USB HID";case 1:return "USB audio";default:return "USB device";}
    }
    if(d.bus==Nvme)return "NVMe namespace";
    if(d.bus==Pci){
        if((d.pciClass>>8)==0x010802)return "NVMe controller";
        if(d.kind==Usb){
            switch(usb_pci_type(d.pciClass)){
            case USB_HC_UHCI:return "USB UHCI controller";case USB_HC_OHCI:return "USB OHCI controller";
            case USB_HC_EHCI:return "USB EHCI controller";case USB_HC_XHCI:return "USB xHCI controller";
            default:return "USB controller";
            }
        }
        if(d.pciId==0x813910ec)return "Realtek RTL8139";
        if(d.pciId==0x11111234)return "QEMU standard VGA";
        return kind(d.kind);
    }
    if(d.kind==Processor&&d.id>=ApCpuBase&&d.id<ApCpuBase+256)return "Application processor";
    if(d.id==LocalApic)return "Local APIC";
    if(d.kind==InterruptController&&d.id>=IoApicBase&&d.id<IoApicBase+16)return "I/O APIC";
    switch(d.id){
    case BootCpu:return "x86 boot processor";
    case ManagedMemory:return "Managed physical memory";
    case Pic:return "8259 PIC";
    case Pit:return "8254 PIT";
    case Hpet:return "HPET";
    case Vga:return "VGA compatible interface";
    case Ps2Keyboard:return "PS/2 keyboard";
    case Ps2Mouse:return "PS/2 mouse";
    case Speaker:return "PC speaker interface";
    case PrimaryIde:return "Primary IDE interface";
    case AtaMaster:return "ATA primary master";
    case AtaSlave:return "ATA primary slave";
    default:return kind(d.kind);
    }
}
const char* busName(uint32_t b){return b==UsbBus?"USB":b==Pci?"PCI":b==Nvme?"NVMe":b==Sata?"SATA":b==Ata?"ATA":b==Legacy?"Legacy":"Platform";}
const char* stateName(uint32_t state){
    return state==Ready?"Ready":state==Detected?"Detected":state==DriverMissing?"Driver missing":state==DriverFailed?"Driver error":state==DriverDisabled?"Disabled":state==ResourcesPending?"Needs resources":"Offline";
}
const char* driverName(const Record& d){
    return d.bus==UsbBus?(d.kind==Usb?"USB Hub Manager":d.state==Ready&&d.kind==Disk?"USB Mass Storage":d.state==Ready&&d.pciClass>>24==3?"USB HID Driver":"Class driver pending"):d.driver?module::filename(module::Id(d.driver)):d.bus==Pci?"No direct binding":"Built-in";
}
char* append(char* p,const char* s){while(*s)*p++=*s++;*p=0;return p;}
char* hex(char* p,uint32_t n,unsigned digits){
    const char* h="0123456789ABCDEF";
    for(unsigned i=digits;i;--i)*p++=h[(n>>(4*(i-1)))&15];
    *p=0;return p;
}
char* dec(char* p,uint32_t n){p=desktop::number(p,n);*p=0;return p;}
const char* driverState(uint32_t state){
    switch(state){
    case driver::Loaded:return "Loaded";
    case driver::NoDevice:return "No device";
    case driver::Disabled:return "Disabled";
    case driver::MissingImage:return "Missing image";
    case driver::InvalidImage:return "Invalid image";
    case driver::InitFailed:return "Init failed";
    case driver::LoadFailed:return "Load failed";
    case driver::PendingResources:return "Needs resources";
    default:return "Pending";
    }
}
struct InfoLines {
    char text[32][72]{};
    unsigned n=0;
    InfoLines()=default;
    char* line(const char* label){return append(text[n++],label);}
    explicit InfoLines(const driver::Record& d){
        append(line("Driver: "),module::filename(module::Id(d.id)));
        append(line("Class: "),kind(d.kind));append(line("State: "),driverState(d.state));
        append(line("Boot policy: "),d.flags&(driver::Required|driver::BootBuiltin)?"Required":"Optional");
        append(line("Current boot: "),d.bootEnabled?"Enabled":"Disabled");
        append(line("Next boot: "),d.nextEnabled?"Enabled":"Disabled");
        append(dec(line("Module ABI: "),d.abi)," / x86 Ring 0");
        if(d.flags&driver::PciClassMatch)hex(line("PCI class match: "),d.target,6);else if(d.flags&driver::PciMatch){auto p=hex(line("PCI vendor/device: "),d.target&65535,4);hex(append(p,":"),d.target>>16,4);}
        else dec(line("Legacy match ID: "),d.target);
        if(d.deviceId)hex(line("Matched device ID: 0x"),d.deviceId,8);
        else append(line("Matched device: "),"None");
        if(d.status!=user::Ok)append(line("Result: "),user::apiError(d.status));
        if(d.bootEnabled!=d.nextEnabled)append(line("Restart required"),"");
    }
    explicit InfoLines(const Record& d){
        append(line("Device: "),name(d));append(line("Class: "),kind(d.kind));
        auto p=append(line("Bus / state: "),busName(d.bus));append(append(p," / "),stateName(d.state));
        append(line("Driver: "),driverName(d));
        if(d.bus==Pci){
            auto b=line("PCI B:D.F: ");b=hex(b,d.bdf>>8,2);b=hex(append(b,":"),(d.bdf>>3)&31,2);hex(append(b,"."),d.bdf&7,1);
            auto id=hex(line("Vendor / device: "),d.pciId&65535,4);hex(append(id,":"),d.pciId>>16,4);
            hex(line("Class / revision: "),d.pciClass,8);
            if(d.kind==Usb){append(line("USB interface: "),usb_controller_name(usb_pci_type(d.pciClass)));
                append(line("Host driver: "),d.driver&&d.state==Ready?"Bound":"Not bound");}
        }
        if(d.bus==UsbBus){
            auto id=hex(line("Vendor / product: "),d.pciId&65535,4);hex(append(id,":"),d.pciId>>16,4);
            dec(line("Parent device ID: "),d.bdf);dec(line("USB port: "),d.port);
            append(line("Speed: "),d.auxPort==USB_LOW?"1.5 Mbit/s":d.auxPort==USB_FULL?"12 Mbit/s":d.auxPort==USB_HIGH?"480 Mbit/s":d.auxPort==USB_SUPER?"5 Gbit/s":"SuperSpeedPlus");
            hex(line("Class / subclass / protocol: "),d.pciClass>>8,6);
            if(d.kind==Usb&&d.capacityLow)dec(line("Hub ports: "),d.capacityLow);
        }
        if(d.id==BootCpu){dec(line("Detected CPUs: "),d.capacityLow);dec(line("Online CPUs: "),d.capacityHigh);dec(line("BSP APIC ID: "),d.auxPort);}
        if(d.kind==Processor&&d.id>=ApCpuBase&&d.id<ApCpuBase+256)dec(line("APIC ID: "),d.auxPort);
        if(d.id==LocalApic){dec(line("Enabled CPUs: "),d.capacityLow);dec(line("BSP APIC ID: "),d.capacityHigh);}
        if(d.kind==InterruptController&&d.id>=IoApicBase&&d.id<IoApicBase+16){dec(line("GSI base: "),d.capacityLow);dec(line("Redirection pins: "),d.capacityHigh);}
        if(d.irq!=NoIrq){dec(line(d.flags&PciIrqHint?"PCI IRQ hint: ":"IRQ: "),d.irq);}
        if(d.flags&Polled)append(line("Mode: "),"Polling");
        if(d.bus==Sata||d.bus==Nvme){dec(line("Parent device ID: "),d.bdf);dec(line(d.bus==Nvme?"Namespace ID: ":"SATA port: "),d.port);}
        else if(d.port&&d.bus!=UsbBus){auto q=hex(line("I/O ports: 0x"),d.port,4);if(d.auxPort)hex(append(q," / 0x"),d.auxPort,4);}
        if(d.mmioLow||d.mmioHigh){auto q=line("MMIO base: 0x");if(d.mmioHigh)q=hex(q,d.mmioHigh,8);hex(q,d.mmioLow,8);}
        if(d.flags&CapacityKiB)append(dec(line("Managed RAM: "),d.capacityLow/1024)," MiB");
        if(d.flags&CapacitySectors){const uint64_t sectors=(uint64_t(d.capacityHigh)<<32)|d.capacityLow;append(dec(line("Capacity: "),uint32_t(sectors>>11))," MiB (512 B sectors)");}
        resource::Catalog rc{};
        if(!d.id||user::resourceCatalog(rc)!=user::Ok)return;
        append(line("Resources: "),rc.flags&resource::Incomplete?"Incomplete":"Managed");
        for(unsigned i=0;i<rc.count&&n<31;++i){
            resource::Record r{};
            if(user::resourceRead(i,r)!=user::Ok||r.owner!=d.id)continue;
            auto q=line(r.kind==resource::Io?"I/O: ":r.kind==resource::Mmio?"MMIO: ":
                r.kind==resource::Irq?"IRQ: ":r.kind==resource::DmaChannel?"DMA channel: ":"DMA buffer: ");
            if(r.kind==resource::Irq||r.kind==resource::DmaChannel)q=dec(q,uint32_t(r.base));
            else {
                if(r.kind!=resource::DmaBuffer){
                    q=append(q,"0x");if(r.base>>32)q=hex(q,uint32_t(r.base>>32),8);
                    q=hex(q,uint32_t(r.base),8);q=append(q," + ");
                }
                q=append(q,"0x");if(r.size>>32)q=hex(q,uint32_t(r.size>>32),8);
                q=hex(q,uint32_t(r.size),8);
            }
            append(q,r.flags&resource::Conflict?" Conflict":r.flags&resource::Estimated?" Reserved bound":
                r.flags&resource::Hint?" Hint":r.flags&resource::Assigned?" Assigned":r.flags&resource::Fixed?" Fixed":" Firmware");
        }
    }
};
Action providerMain(const Services* api,Session& session){
    if(!acceptsText(api))return Action::Rejected;
    const bool gui=nativeWindow(*api,session,module::Id::DeviceManager);
    GuiWindow win{};GuiPlacement placement{};
    if(gui&&!api->gui->open(&win,&placement,session.mode,session.prefs.accent,"Devices",540,370))return Action::Rejected;
    const unsigned active=settings::hostedIndex();const bool hosted=gui&&active!=user::Invalid;
    settings::Catalog sections{};if(hosted&&(!settings::load(sections)||active>=sections.count))return Action::Rejected;
    Catalog catalog{};driver::Catalog dc{};pnp::Status live{};unsigned cursor=0,top=0,detailTop=0;uint32_t selectedId=0;
    bool detail=false,available=false,drivers=false,confirm=false;
    const char* notice=nullptr;
    auto count=[&](){return drivers?dc.count:catalog.count;};
    auto refresh=[&](){
        user::pnpStatus(live);
        if(drivers){available=user::driverCatalog(dc)==user::Ok;if(!available)dc={};}
        else {available=user::deviceCatalog(catalog)==user::Ok;if(!available)catalog={};}
        if(cursor>=count())cursor=count()?count()-1:0;
        if(!drivers&&selectedId){
            bool found=false;Record r{};
            for(unsigned i=0;i<catalog.count;++i)if(user::deviceRead(i,r)==user::Ok&&r.id==selectedId){cursor=i;found=true;break;}
            if(!found){detail=false;detailTop=0;selectedId=0;}
        }
    };
    refresh();
    auto body=[&](){const auto r=win.frame;return GdiRect{r.x+(hosted?158:14),r.y+41,r.w-(hosted?172:28),r.h-55};};
    auto nav=[&](){const auto r=win.frame;return GdiRect{r.x+1,r.y+28,145,r.h-29};};
    auto rows=[&](){const int n=gui?(body().h-109)/22:19;return unsigned(n>0?n:1);};
    auto button=[&](GdiRect b,unsigned i){const int n=drivers?4:3;return GdiRect{b.x+int(i)*b.w/n,b.y+b.h-31,b.w/n-4,25};};
    auto viewButton=[&](GdiRect b){return GdiRect{b.x+b.w-128,b.y+5,128,22};};
    auto toggle=[&](){
        driver::Record d{};
        if(!drivers||!count()||user::driverRead(cursor,d)!=user::Ok||d.flags&(driver::Required|driver::BootBuiltin))return;
        if(!confirm){confirm=true;notice="Confirm change with F3 or Apply";return;}
        confirm=false;
        const auto rc=user::driverConfigure({d.id,d.nextEnabled?0u:1u,dc.revision});
        refresh();notice=rc==user::Ok?"Saved. Restart to apply.":rc==user::Unavailable?"Save failed. Check system disk.":user::apiError(rc);
        if(rc==user::Ok)api->log("DRIVER POLICY UI SAVED\r\n");
    };
    auto row=[&](GdiRect b,unsigned i){return GdiRect{b.x,b.y+47+int(i)*22,b.w,22};};
    auto draw=[&](){
        char title[64];append(dec(append(title,drivers?"Registered drivers: ":"Detected devices: "),count()),drivers?(dc.flags&driver::ConfigFallback?" (defaults)":""):(catalog.flags&Incomplete?" (partial)":""));
        if(!available)append(title,"Inventory unavailable");
        if(cursor<top)top=cursor;if(cursor>=top+rows())top=cursor-rows()+1;
        Record selected{};driver::Record dr{};
        const bool valid=count()&&(drivers?user::driverRead(cursor,dr):user::deviceRead(cursor,selected))==user::Ok;
        if(!drivers)selectedId=valid?selected.id:0;
        char pnpLine[80];auto q=append(pnpLine,live.flags&pnp::Active?"Plug & Play: live   +":"Plug & Play: unavailable   +");
        q=dec(q,live.added);q=dec(append(q,"  -"),live.removed);dec(append(q,"  Changed "),live.changed);
        InfoLines info;
        if(detail&&valid)info=drivers?InfoLines(dr):InfoLines(selected);
        const char* selectedName=drivers?module::filename(module::Id(dr.id)):name(selected);
        const char* change=confirm?"Apply":dr.nextEnabled?"Disable":"Enable";
        const bool canChange=drivers&&valid&&!(dr.flags&(driver::Required|driver::BootBuiltin));
        if(gui){
            const auto& g=*api->gdi;const auto b=body();
            api->gui->begin(&win);
            if(theme::aurora())theme::panel(g.fill,b.x-9,b.y-10,b.w+17,b.h+17,theme::PanelBg);
            if(hosted){
                auto n=nav();g.paint(n,theme::SidebarBg);
                theme::vline(g.fill,n.x+n.w-1,n.y,n.h,theme::SidebarEdge);
                const unsigned slots=unsigned(n.h>24?(n.h-24)/35:1),first=active>=slots?active-slots+1:0;
                for(unsigned i=first;i<sections.count&&i<first+slots;++i){
                    GdiRect r{n.x+6,n.y+10+int(i-first)*35,n.w-13,30};
                    if(i==active){
                        theme::navigation(g.fill,r.x,r.y,r.w,r.h);
                    }
                    icons::application(g.fill,r.x+5,r.y+4,sections.rows[i].iconProgram,22);
                    g.caption(r.x+30,r.y+7,r.w-31,i==active?theme::SelectedText:theme::TextPrimary,sections.rows[i].name);
                }
            }
            if(!theme::aurora())theme::hline(g.fill,b.x,b.y,b.w,theme::HeaderLine);
            g.caption(b.x,b.y+10,b.w-120,theme::TextPrimary,detail&&valid?selectedName:title);
            api->gui->button(viewButton(b),drivers?"Devices [F2]":"Drivers [F2]",true);
            if(detail&&valid){
                const unsigned per=rows();if(detailTop>=info.n)detailTop=0;
                for(unsigned i=detailTop;i<info.n&&i<detailTop+per;++i){
                    auto r=row(b,i-detailTop);g.caption(r.x+5,r.y+4,r.w-8,theme::TextPrimary,info.text[i]);
                }
            }else{
                const int a=b.w*(drivers?40:53)/100,c=b.w*(drivers?73:70)/100;
                theme::gradientV(g.fill,b.x,b.y+28,b.w,19,theme::PanelBg,theme::HeaderBg);
                theme::outline(g.fill,b.x,b.y+28,b.w,19,theme::HeaderLine);
                g.caption(b.x+6,b.y+31,a-8,theme::TextMuted,drivers?"Driver":"Device");
                g.caption(b.x+a,b.y+31,c-a,theme::TextMuted,drivers?"State":"Bus");
                g.caption(b.x+c,b.y+31,b.w-c-4,theme::TextMuted,drivers?"Next boot":"Status");
                for(unsigned i=top;i<count()&&i<top+rows();++i){
                    Record d{};driver::Record r{};
                    if((drivers?user::driverRead(i,r):user::deviceRead(i,d))!=user::Ok)continue;
                    auto rowRect=row(b,i-top);
                    g.paint(rowRect,i==cursor?theme::SelectedRowBg:i%2?theme::RowOdd:theme::RowEven);
                    if(theme::aurora())g.fill(rowRect.x,rowRect.y+rowRect.h-1,rowRect.w,1,0xdcdfe5);
                    if(i==cursor)g.fill(rowRect.x,rowRect.y,3,rowRect.h,theme::SelectedRowBar);
                    g.caption(rowRect.x+6,rowRect.y+4,a-10,theme::TextPrimary,drivers?module::filename(module::Id(r.id)):name(d));
                    g.caption(rowRect.x+a,rowRect.y+4,c-a,theme::TextPrimary,drivers?driverState(r.state):busName(d.bus));
                    const char* statusLabel=drivers?(r.flags&(driver::Required|driver::BootBuiltin)?"Required":r.nextEnabled?"On":"Off"):stateName(d.state);
                    const bool isOk=drivers?(r.state==driver::Loaded):(d.state==Ready);
                    const bool isErr=!drivers && (d.state==DriverFailed||d.state==Offline||d.state==DriverMissing);
                    const bool isWarn=!drivers && (d.state==Detected||d.state==ResourcesPending);
                    const int pw=rowRect.w-c-8;
                    if(pw>=48){
                        const unsigned pBg=isOk?theme::PillOkBg:isErr?theme::PillErrBg:isWarn?theme::PillWarnBg:theme::PillNeutralBg;
                        const unsigned pBd=isOk?theme::PillOkBorder:isErr?theme::PillErrBorder:isWarn?theme::PillWarnBorder:theme::PillNeutralBorder;
                        const unsigned pTx=isOk?theme::PillOkText:isErr?theme::PillErrText:isWarn?theme::PillWarnText:theme::PillNeutralText;
                        const int ideal=theme::aurora()?int(strlen(statusLabel))*GUI_FONT_W+10:90;
                        const int pillW=pw<ideal?pw:ideal;
                        theme::pillBox(g.fill,rowRect.x+c,rowRect.y+3,pillW,rowRect.h-6,pBg,pBd);
                        g.caption(rowRect.x+c+5,rowRect.y+4,pillW-8,pTx,statusLabel);
                    }else{
                        g.caption(rowRect.x+c,rowRect.y+4,rowRect.w-c,isOk?theme::PillOkText:isErr?theme::PillErrText:theme::TextMuted,statusLabel);
                    }
                }
            }
            if(drivers){
                const char* msg=notice?notice:(valid&&dr.bootEnabled!=dr.nextEnabled?"Restart required":"Changes apply on restart");
                g.caption(b.x,b.y+b.h-52,b.w,0x55697a,msg);
                api->gui->button(button(b,0),detail?"Back":"Details",valid);
                api->gui->button(button(b,1),change,canChange);
                api->gui->button(button(b,2),"Prev",detail?detailTop>0:top>0);
                api->gui->button(button(b,3),"Next",detail?detailTop+rows()<info.n:top+rows()<count());
            }else{
                g.caption(b.x,b.y+b.h-52,b.w,0x55697a,pnpLine);
                api->gui->button(button(b,0),detail?"Back":"Details",valid);
                api->gui->button(button(b,1),"Prev",detail?detailTop>0:top>0);
                api->gui->button(button(b,2),"Next",detail?detailTop+rows()<info.n:top+rows()<count());
            }
            api->gui->present(&win);
        }else{
            const auto field=api->conio->field;for(int y=0;y<25;++y)field(0,y,80,0x17,"");
            field(0,0,80,0x30,drivers?"  OS   /   DRIVER MANAGER":"  OS   /   DEVICES");
            field(2,2,76,0x1f,detail&&valid?selectedName:title);
            if(detail&&valid){for(unsigned i=detailTop;i<info.n&&i<detailTop+rows();++i)field(2,4+int(i-detailTop),76,0x17,info.text[i]);}
            else {
                field(2,3,36,0x1f,drivers?"Driver":"Device");field(39,3,14,0x1f,drivers?"State":"Bus");field(54,3,24,0x1f,drivers?"Next boot":"Status");
                for(unsigned i=top;i<count()&&i<top+rows();++i){
                    Record d{};driver::Record r{};if((drivers?user::driverRead(i,r):user::deviceRead(i,d))!=user::Ok)continue;
                    const int y=4+int(i-top);const auto c=i==cursor?0x30:0x17;
                    field(2,y,36,c,drivers?module::filename(module::Id(r.id)):name(d));field(39,y,14,c,drivers?driverState(r.state):busName(d.bus));
                    field(54,y,24,c,drivers?(r.flags&(driver::Required|driver::BootBuiltin)?"Required":r.nextEnabled?"On":"Off"):stateName(d.state));
                }}
            field(2,23,76,0x1e,drivers?(notice?notice:"Changes apply on restart"):pnpLine);
            field(0,24,80,0x30,drivers?" F2 Devices  Up/Down  Enter Details  F3 Toggle  F5 Refresh  Esc Close":" F2 Drivers   Up/Down Select  PgUp/PgDn  Enter Details  F5 Refresh  Esc Close");
        }
    };
    auto nextPage=[&](bool forward){
        if(detail){Record d{};driver::Record r{};if((drivers?user::driverRead(cursor,r):user::deviceRead(cursor,d))!=user::Ok)return;InfoLines info=drivers?InfoLines(r):InfoLines(d);
            if(forward&&detailTop+rows()<info.n)detailTop+=rows();
            else if(!forward)detailTop=detailTop>rows()?detailTop-rows():0;
        }else if(forward&&top+rows()<count()){top+=rows();cursor=top;}
        else if(!forward){top=top>rows()?top-rows():0;cursor=top;}
    };
    draw();api->log("DEVICES READY\r\n");
    for(;;){
        Pointer p{};int key=gui?api->event(&p):api->conio->event(nullptr);
        if(key==K_TASK_REFRESH){confirm=false;refresh();draw();api->log("DEVICES PNP REFRESH\r\n");continue;}
        if(gui){
            const int op=api->gui->input(&win,key,&p);
            if(op==GUI_CLOSE)return returnFromApp(session);
            if(op==GUI_HANDLED)continue;
            if(key==K_WINDOW_REFRESH){confirm=false;refresh();draw();continue;}
            if(op!=GUI_PASS){draw();continue;}
            if(hosted&&key==K_TAB&&settings::selectHosted((active+1)%sections.count))return returnFromApp(session);
            if(hosted&&key==K_F1){const auto* task=sections.find("Tasks");if(task&&settings::selectHosted(unsigned(task-sections.rows)))return returnFromApp(session);}
            if(key==K_POINTER&&(p.pressed&1)){
                const auto b=body(),n=nav();
                if(hosted&&n.contains(p.x,p.y)){
                    const unsigned slots=unsigned(n.h>24?(n.h-24)/35:1),first=active>=slots?active-slots+1:0;
                    if(p.y>=n.y+12){const unsigned i=first+unsigned(p.y-n.y-12)/35;if(i<sections.count&&i!=active&&settings::selectHosted(i))return returnFromApp(session);}
                    continue;
                }
                if(viewButton(b).contains(p.x,p.y))key=K_F2;else if(button(b,0).contains(p.x,p.y))key=K_ENTER;
                else if(button(b,1).contains(p.x,p.y))key=drivers?K_F3:K_PAGEUP;
                else if(button(b,2).contains(p.x,p.y))key=drivers?K_PAGEUP:K_PAGEDOWN;else if(drivers&&button(b,3).contains(p.x,p.y))key=K_PAGEDOWN;
                else if(!detail){for(unsigned i=top;i<count()&&i<top+rows();++i)if(row(b,i-top).contains(p.x,p.y)){if(cursor!=i){confirm=false;notice=nullptr;}cursor=i;break;}}
            }
        }
        if(key!=K_F3&&key!=K_POINTER){confirm=false;notice=nullptr;}
        if(key==K_F2){drivers=!drivers;cursor=top=detailTop=0;selectedId=0;detail=false;refresh();if(drivers)api->log("DRIVERS READY\r\n");}
        else if(key==K_F3&&drivers)toggle();
        else if(key==K_ESC){if(!detail)return returnFromApp(session);detail=false;}
        else if(key==K_F10)return Action::Shutdown;
        else if(key==K_ENTER&&count()){detail=!detail;detailTop=0;if(detail)api->log("DEVICE DETAILS READY\r\n");}
        else if(key==K_F5){refresh();api->log("DEVICES REFRESH\r\n");}
        else if(key==K_PAGEUP)nextPage(false);
        else if(key==K_PAGEDOWN)nextPage(true);
        else if(!detail&&key==K_UP&&cursor)--cursor;
        else if(!detail&&key==K_DOWN&&cursor+1<count())++cursor;
        else if(!detail&&key==K_HOME)cursor=0;
        else if(!detail&&key==K_END&&count())cursor=count()-1;
        draw();
    }
}
}
extern "C" void app_main(unsigned){os::app::runSystem(providerMain,os::module::Id::DeviceManager);}
