// Minimal root-port discovery client of UsbHostApi. No class driver or raw
// register access; it reads descriptors and addresses one device at a time.
// Runs only on the serialized scheduler path, never in an interrupt.
#ifdef OS_USB_TRANSFER_DIAGNOSTICS
#include "usb_transfer_diagnostics.inc"
#endif
struct RootProbe {
#ifdef OS_USB_TRANSFER_DIAGNOSTICS
    UsbTransferDiagnostic diag;
#endif
    uint32_t owner=0,host=0,ports=0,port=0,stage=0,device=0,endpoint=0,ticket=0,next=0,speed=0,packet=0;bool cleanupSuccess=false;
    uint32_t seen[8]{};uint8_t bytes[18]{};uint32_t type=0;
    void attach(uint32_t id,uint32_t h,uint32_t n){*this={};owner=id;host=h;ports=n;}
    void detached(){
        if(ticket){UsbCompletion c{};usbHostApi.result(ticket,&c);}
#ifdef OS_USB_TRANSFER_DIAGNOSTICS
        diag.detached();
#endif
        *this={};
    }
    void done(bool success){
        if(!success&&stage!=5){logNumber("USB ROOT FAILURE stage=",stage);logNumber(" speed=",speed);serial("\r\n");} stage=5;cleanupSuccess=success;
        if(endpoint){if(usbHostApi.closeEndpoint(endpoint)!=USB_OK)return;endpoint=0;}
        if(device){if(usbHostApi.closeDevice(device)!=USB_OK)return;device=0;}
        if(!success){serial("USB ROOT PROBE FAILED");logNumber(" port=",port);serial("\r\n");}
        stage=0;next=timerTicks()+10;
    }
    bool get(unsigned length){
        UsbTransfer t{};t.buffer=bytes;t.bytes=length;t.timeoutMs=1000;t.direction=USB_IN;
        t.setup[0]=0x80;t.setup[1]=6;t.setup[3]=1;t.setup[6]=uint8_t(length);
        return usbHostApi.submit(endpoint,&t,&ticket)==USB_OK;
    }
    void poll(uint32_t now){
        if(!host)return;
#ifdef OS_USB_TRANSFER_DIAGNOSTICS
        if(stage==6){
            const auto rc=diag.poll();if(rc==USB_PENDING)return;
            if(rc!=USB_OK)serial(type==USB_HC_XHCI?"XHCI DIAG FAILED\r\n":"EHCI DIAG FAILED\r\n");done(rc==USB_OK);return;
        }
#endif
        if(stage==5){done(cleanupSuccess);return;}
        if(stage==0){
            if(int32_t(now-next)<0)return;next=now+10;
            for(uint32_t p=1;p<=ports&&p<=255;++p){UsbPortStatus s{};
                if(usbHostApi.portStatus(host,p,&s)!=USB_OK)return;
                if(!(s.flags&USB_PORT_CONNECTED)){seen[p/32]&=~(1u<<(p%32));continue;}
                if((seen[p/32]&(1u<<(p%32)))&&!(s.changes&USB_PORT_CONNECTED))continue;
                const auto rc=usbHostApi.portCommand(host,p,USB_PORT_RESET);
                if(rc==USB_BUSY)return;
                seen[p/32]|=1u<<(p%32);port=p;speed=s.speed;
                if(rc!=USB_PENDING&&rc!=USB_OK){done(false);return;}
                stage=1;return;
            }return;
        }
        if(stage==1){UsbPortStatus s{};
            if(usbHostApi.portStatus(host,port,&s)!=USB_OK){done(false);return;}
            if(!(s.flags&USB_PORT_CONNECTED)){done(type==USB_HC_EHCI);return;}
            if(s.flags&USB_PORT_RESETTING)return;
            if(!(s.flags&USB_PORT_ENABLED)){done(false);return;}
            speed=s.speed;const uint32_t initial=speed>=USB_SUPER?512u:speed==USB_HIGH?64u:8u;UsbDeviceConfig d{0,port,speed,initial};UsbEndpointConfig e{0,USB_OUT,USB_CONTROL,initial,0,0,0};
            auto rc=usbHostApi.openDevice(host,&d,&device);if(rc!=USB_OK){logNumber("USB ROOT OPEN DEVICE rc=",rc);serial("\r\n");done(false);return;} rc=usbHostApi.openEndpoint(device,&e,&endpoint);if(rc!=USB_OK){logNumber("USB ROOT OPEN EP rc=",rc);serial("\r\n");done(false);return;} if(!get(8)){done(false);return;}
            stage=2;return;
        }
        if(stage==2||stage==4){UsbCompletion c{};auto rc=usbHostApi.result(ticket,&c);
            if(rc==USB_PENDING||rc==USB_BUSY)return;
            ticket=0;if(rc!=USB_OK||c.status!=USB_OK||c.actual!=(stage==2?8u:18u)||bytes[0]!=18||bytes[1]!=1){logNumber("USB ROOT RESULT rc=",rc);logNumber(" status=",c.status);logNumber(" actual=",c.actual);logNumber(" b0=",bytes[0]);logNumber(" b1=",bytes[1]);serial("\r\n");done(false);return;}
            if(stage==2){packet=speed>=USB_SUPER?(bytes[7]==9?512u:0u):bytes[7];if(speed>=USB_SUPER?packet!=512:((speed==USB_HIGH&&packet!=64)||(packet!=8&&packet!=16&&packet!=32&&packet!=64))){done(false);return;}
                if(usbHostApi.closeEndpoint(endpoint)!=USB_OK){done(false);return;}endpoint=0;
                UsbEndpointConfig e{0,USB_OUT,USB_CONTROL,packet,0,0,0};
                if(usbHostApi.openEndpoint(device,&e,&endpoint)!=USB_OK){done(false);return;}stage=3;return;
            }
            serial("USB ROOT DEVICE DESCRIPTOR OK");logNumber(" port=",port);logNumber(" speed=",speed);
            logNumber(" vid=",uint32_t(bytes[8])|(uint32_t(bytes[9])<<8));logNumber(" pid=",uint32_t(bytes[10])|(uint32_t(bytes[11])<<8));
            logNumber(" bytes=",c.actual);logNumber(" host=",owner);serial(" hcd=");serial(usb_controller_name(type));serial("\r\n");
#ifdef OS_USB_TRANSFER_DIAGNOSTICS
            if(type==USB_HC_EHCI||type==USB_HC_XHCI){if(diag.start(device,endpoint,speed,type==USB_HC_XHCI)){stage=6;return;}serial(type==USB_HC_XHCI?"XHCI DIAG FAILED\r\n":"EHCI DIAG FAILED\r\n");done(false);return;}
#endif
            done(true);return;
        }
        if(stage==3){auto rc=usbHostApi.addressDevice(device);
            if(rc==USB_PENDING||rc==USB_BUSY)return;
            if(rc!=USB_OK){done(false);return;}
            serial("USB ROOT SET_ADDRESS OK\r\n");if(!get(18)){done(false);return;}stage=4;
        }
    }
};
struct ProbeNode {ProbeNode* next;RootProbe probe;};ProbeNode* rootProbes=nullptr;
