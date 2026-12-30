// Release USB Hub Manager. The diagnostic build deliberately uses the old
// isolated root transfer client so that test class traffic never owns production devices.
#ifdef OS_USB_TRANSFER_DIAGNOSTICS
#include "usb_root_diagnostics.inc"
#else
static void* alloc(uint32_t);static void free(void*);
#include "usb_mass_storage.inc"
struct HubNode;
struct HidLink {HidLink* next;usb::hid::Interface spec;usb::hid::State state;uint32_t endpoint;usb::hid::MouseLayout layout;bool active,reported,wheelReported;uint8_t report[64];};
struct HubPortEntry {HubNode* child;uint32_t retry;};
struct HubNode {
    HubNode* next;HubNode* parent;
    HubPortEntry* ports;HidLink* hid;UsbDisk* disk;
    uint32_t count,upstream,depth,id,handle,ep,speed,packet,powerDelay,characteristics;
    usb::Identity identity;
};
static uint32_t nextUsbId=device::UsbIdBase;
static void* alloc(uint32_t);static void free(void*);
struct RootProbe {
    enum Stage:unsigned {Idle,ReadStatus,ClearChanges,Act,Reset,WaitReset,ClearReset,Open,OpenEp,
        Read8,CloseEp,Reopen,Address,Read18,Config9,ConfigAll,SetConfig,HubDesc,ConfigureHub,Depth,Power,Publish,Remove,Disable,HidProtocol,HidIdle,HidOpen,HidDescriptor,StorageOpen,StorageIdentify};
    uint32_t owner=0,host=0,type=0,ticket=0,port=0,speed=0,status=0,changes=0,actual=0;
    uint32_t deadline=0,next=0,configLength=0,powerPort=0,scanPort=0;
    Stage stage=Idle;
    HubNode root{},*cursor=nullptr,*parent=nullptr,*node=nullptr,*removeTarget=nullptr;
    bool failure=false,haltScanning=false,hidTurn=true,addressWaiting=false;
    HidLink *setupHid=nullptr,*lastHid=nullptr,*pendingHid=nullptr;uint32_t hidTicket=0;
    uint8_t data[4096]{};
    void attach(uint32_t id,uint32_t h,uint32_t n){
        owner=id;host=h;root.id=id;root.count=n;
        root.ports=static_cast<HubPortEntry*>(alloc(n*sizeof(HubPortEntry)));
        if(root.ports)memset(root.ports,0,n*sizeof(HubPortEntry));else host=0;
        cursor=&root;
    }
    void detached(){
        if(ticket){UsbCompletion c{};usbHostApi.result(ticket,&c);ticket=0;}
        if(hidTicket){UsbCompletion c{};usbHostApi.result(hidTicket,&c);hidTicket=0;}
        // Called only after the HCD is stopped (all DMA revoked).
        for(auto* p=root.next;p;){auto* q=p->next;if(p->id)records.erase(p->id);dropHid(p);if(p->disk){p->disk->detach();free(p->disk);}if(p->ports)free(p->ports);free(p);p=q;}
        if(root.ports)free(root.ports);root={};host=0;plugAndPlay.publish();
    }
    HubPortEntry& portEntry(){return parent->ports[port-1];}
    void idle(uint32_t now){stage=Idle;node=nullptr;parent=nullptr;next=now+1;}
    // Single in-flight control request per controller. Buffer always lives
    // with this manager until result() returns a terminal completion.
    uint32_t control(uint32_t ep,uint8_t rt,uint8_t req,uint16_t value,uint16_t index,uint16_t length){
        if(!ticket){
            UsbTransfer t{};t.buffer=length?data:nullptr;t.bytes=length;t.timeoutMs=750;t.direction=(rt&128)?USB_IN:USB_OUT;
            t.setup[0]=rt;t.setup[1]=req;t.setup[2]=uint8_t(value);t.setup[3]=uint8_t(value>>8);
            t.setup[4]=uint8_t(index);t.setup[5]=uint8_t(index>>8);t.setup[6]=uint8_t(length);t.setup[7]=uint8_t(length>>8);
            const auto rc=usbHostApi.submit(ep,&t,&ticket);return rc==USB_OK||rc==USB_BUSY?USB_PENDING:rc;
        }
        UsbCompletion c{};const auto rc=usbHostApi.result(ticket,&c);
        if(rc==USB_PENDING||rc==USB_BUSY)return USB_PENDING;
        ticket=0;actual=c.actual;return rc==USB_OK?c.status:rc;
    }
    uint32_t descriptor(unsigned length,unsigned dtype){return control(node->ep,0x80,6,uint16_t(dtype<<8),0,uint16_t(length));}
    uint32_t portStatus(){
        if(parent==&root){
            UsbPortStatus s{};auto rc=usbHostApi.portStatus(host,port,&s);
            status=s.flags;changes=s.changes;speed=s.speed;return rc;
        }
        const auto rc=control(parent->ep,0xa3,0,0,uint16_t(port),4);
        if(rc!=USB_OK)return rc;if(actual!=4)return USB_IO_ERROR;
        const auto p=usb::decodePort(data,parent->speed>=USB_SUPER);
        status=0;if(p.status&1)status|=USB_PORT_CONNECTED;if(p.status&2)status|=USB_PORT_ENABLED;
        if(p.status&16)status|=USB_PORT_RESETTING;if(p.status&8)status|=USB_PORT_OVERCURRENT;
        speed=p.speed;changes=p.change;return USB_OK;
    }
    uint32_t clearChanges(){
        if(parent==&root){if(!changes)return USB_OK;auto rc=usbHostApi.portCommand(host,port,USB_PORT_CLEAR_CHANGE);if(rc==USB_OK)changes=0;return rc;}
        // C_PORT_CONNECTION .. C_PORT_RESET; SuperSpeed has additional
        // change selectors 25,26,29 for warm reset/link/config errors.
        unsigned bit=0;while(bit<8&&!(changes&(1u<<bit)))++bit;
        if(bit==8){changes=0;return USB_OK;}
        const unsigned feature=bit<5?16+bit:bit==5?29:bit==6?25:26;
        const auto rc=control(parent->ep,0x23,1,uint16_t(feature),uint16_t(port),0);
        if(rc==USB_OK){changes&=~(1u<<bit);return USB_PENDING;}return rc;
    }
    void beginRemove(HubNode* victim,bool bad,uint32_t now){
        if(!victim){idle(now);return;}
        removeTarget=victim;failure=bad;stage=Remove;cursor=&root;scanPort=0;
        if(bad){logNumber("USB ENUM ERROR depth=",victim->depth);logNumber(" port=",victim->upstream);serial("\r\n");}
    }
    void reject(uint32_t now,uint32_t rc){
        logNumber("USB ENUM REJECT stage=",stage);logNumber(" status=",rc);logNumber(" port=",port);serial("\r\n");
        if(type!=USB_HC_XHCI&&stage>=Reset&&stage<=Address&&parent){stage=Disable;deadline=now+100;return;}
        failedPort(now);
    }
    void failedPort(uint32_t now){
        if(node){beginRemove(node,true,now);return;}
        if(parent)portEntry().retry=now+100;
        idle(now);
    }
    void dropHid(HubNode* n){for(auto* h=n->hid;h;){auto* next=h->next;if(h->active)usbHidInput.detach(h->state,h->spec.protocol);free(h);h=next;}n->hid=nullptr;}
    bool closeHid(HubNode* n){
        for(auto* h=n->hid;h;h=h->next)if(h->endpoint){auto rc=usbHostApi.closeEndpoint(h->endpoint);if(rc!=USB_OK)return false;h->endpoint=0;}
        lastHid=nullptr;dropHid(n);return true;
    }
    void nextSetup(){setupHid=setupHid->next;stage=setupHid?(setupHid->spec.protocol==1?HidProtocol:HidDescriptor):(node->disk?StorageOpen:Publish);}
    void discoverHid(){
        uint32_t pos=0;usb::hid::Interface spec{};HidLink** tail=&node->hid;
        while(usb::hid::nextInterface(data,actual,pos,spec)){
            auto* h=static_cast<HidLink*>(alloc(sizeof(HidLink)));if(!h)break;*h={};h->spec=spec;*tail=h;tail=&h->next;
        }
        setupHid=node->hid;
    }
    void disableHid(HidLink* h){
        if(h->active)usbHidInput.detach(h->state,h->spec.protocol);h->active=false;
        for(auto* n=root.next;n;n=n->next){bool found=false,active=false;for(auto* q=n->hid;q;q=q->next){found|=q==h;active|=q->active;}
            if(found&&!active){auto* record=records.find(n->id);if(record){record->state=DriverFailed;plugAndPlay.publish();}break;}}
    }    bool pollHid(uint32_t now){
        // All pending interrupt jobs complete before hub/control requests start.
        if(hidTicket){UsbCompletion c{};const auto rc=usbHostApi.result(hidTicket,&c);if(rc==USB_PENDING||rc==USB_BUSY)return true;
            hidTicket=0;auto* h=pendingHid;pendingHid=nullptr;
            if(rc==USB_OK&&c.status==USB_OK){
                                bool valid=false;
                if(h->spec.protocol==1)valid=usbHidInput.keyboard(h->state,h->report,c.actual,now);
                else if(h->layout.bytes){unsigned b=0;int x=0,y=0,z=0;valid=usb::hid::mouseReport(h->layout,h->report,c.actual,b,x,y,z);
                    if(valid){usbHidInput.relative(h->state,b,x,y,z);if(z&&!h->wheelReported){h->wheelReported=true;serial("USB HID WHEEL REPORT OK\r\n");}}}
                else valid=usbHidInput.pointer(h->state,h->report,c.actual);
                if(valid&&!h->reported){h->reported=true;serial(h->spec.protocol==1?"USB HID KEYBOARD REPORT OK\r\n":"USB HID MOUSE REPORT OK\r\n");}
            }else if(rc!=USB_OK||c.status!=USB_TIMEOUT){
                // Stalled/broken endpoints do not keep keys/buttons pressed. The
                // topology scanner will remove the device if it disconnected.
                disableHid(h);
            }
            hidTurn=false;return true;
        }
        if(!hidTurn)return false;
        HidLink* first=nullptr,*selected=nullptr;bool after=lastHid==nullptr;
        for(auto* n=root.next;n;n=n->next)for(auto* h=n->hid;h;h=h->next){
            if(h->active){if(!first)first=h;if(after&&!selected)selected=h;}
            if(h==lastHid)after=true;
        }
        if(!selected)selected=first;if(!selected)return false;lastHid=selected;
        UsbTransfer t{};t.buffer=selected->report;t.bytes=selected->spec.protocol==1?8u:(selected->layout.bytes?selected->layout.bytes:3u);t.direction=USB_IN;t.timeoutMs=30;
        auto rc=usbHostApi.submit(selected->endpoint,&t,&hidTicket);
        if(rc==USB_OK){pendingHid=selected;return true;}
        if(rc==USB_BUSY)return true;
        disableHid(selected);hidTurn=false;return false;
    }
    // Finish an already submitted enumerator/HID request before a disk command.
    // Do not start new scanning or teardown while Files owns a volume.
    bool drainForDisk(){
        const auto until=timerTicks()+200;
        while(hidTicket||ticket||addressWaiting){
            if(hidTicket)pollHid(timerTicks());else poll(timerTicks(),false);
            if(int32_t(timerTicks()-until)>=0)return false;
            UsbDisk::wait();
        }
        return true;
    }
    bool unlinkLeaf(HubNode* leaf){
        if(leaf->disk){
            auto* d=leaf->disk;if(!d->detach())return false;
            if(d->in){if(usbHostApi.closeEndpoint(d->in)!=USB_OK)return false;d->in=0;}
            if(d->out){if(usbHostApi.closeEndpoint(d->out)!=USB_OK)return false;d->out=0;}
            free(d);leaf->disk=nullptr;
        }
        if(!closeHid(leaf))return false;
        if(leaf->ep){auto rc=usbHostApi.closeEndpoint(leaf->ep);if(rc!=USB_OK)return false;leaf->ep=0;}
        if(leaf->handle){auto rc=usbHostApi.closeDevice(leaf->handle);if(rc!=USB_OK)return false;leaf->handle=0;}
        if(leaf->id){records.erase(leaf->id);plugAndPlay.publish();logNumber("USB DEVICE REMOVED id=",leaf->id);serial("\r\n");}
        auto& p=leaf->parent->ports[leaf->upstream-1];p.child=nullptr;p.retry=0;
        for(auto** q=&root.next;*q;q=&(*q)->next)if(*q==leaf){*q=leaf->next;break;}
        if(leaf->ports)free(leaf->ports);free(leaf);return true;
    }
    void remove(uint32_t now){
        // Iterative leaf-first teardown; never close a parent with children.
        auto* leaf=removeTarget;
        for(;;){HubNode* child=nullptr;for(unsigned i=0;i<leaf->count;++i)if(leaf->ports[i].child){child=leaf->ports[i].child;break;}
            if(!child)break;leaf=child;}
        const bool last=leaf==removeTarget;auto* upstream=leaf->parent;unsigned p=leaf->upstream;
        if(!unlinkLeaf(leaf))return;
        if(last){if(failure)upstream->ports[p-1].retry=now+100;removeTarget=nullptr;idle(now);}
    }
    bool publishNode(){
        if(nextUsbId==UINT32_MAX)return false;
        auto& d=node->identity;device::Record r{};r.id=++nextUsbId;r.bus=UsbBus;r.irq=NoIrq;
        r.bdf=node->parent->id;r.port=node->upstream;r.auxPort=node->speed;r.capacityLow=node->count;
        r.pciId=d.vid|(d.pid<<16);r.pciClass=(d.cls<<24)|(d.sub<<16)|(d.protocol<<8);
        r.kind=d.cls==9?Usb:d.cls==8?Disk:d.cls==3&&d.sub==1&&d.protocol==1?Keyboard:
            d.cls==3&&d.sub==1&&d.protocol==2?Mouse:d.cls==1?Audio:Other;
        bool hidReady=false;for(auto* h=node->hid;h;h=h->next)if(h->active){hidReady=true;if(d.cls!=3)r.pciClass=0x03010000|(h->spec.protocol<<8);if(r.kind==Other)r.kind=h->spec.protocol==1?Keyboard:Mouse;break;}
                r.state=d.cls==9||hidReady?Ready:DriverMissing;
        if(node->disk){auto& m=*node->disk;r.kind=Disk;r.pciClass=0x08065000;
            r.state=m.online&&m.block.sectors?Ready:DriverFailed;
            if(m.block.sectors){r.flags|=CapacitySectors;r.capacityLow=uint32_t(m.block.sectors);r.capacityHigh=uint32_t(m.block.sectors>>32);}
        }
        if(!records.add(r,alloc,free))return false;
        node->id=r.id;if(node->disk)node->disk->id=r.id;plugAndPlay.publish();
        if(node->parent==&root){serial("USB ROOT DEVICE DESCRIPTOR OK");logNumber(" port=",node->upstream);logNumber(" speed=",node->speed);
            logNumber(" vid=",d.vid);logNumber(" pid=",d.pid);logNumber(" bytes=",18);logNumber(" host=",owner);serial(" hcd=");serial(usb_controller_name(type));serial("\r\n");}
        logNumber("USB DEVICE READY id=",r.id);logNumber(" parent=",r.bdf);logNumber(" port=",r.port);logNumber(" depth=",node->depth);
        logNumber(" class=",d.cls);logNumber(" vid=",d.vid);logNumber(" pid=",d.pid);logNumber(" speed=",node->speed);serial("\r\n");
        if(hidReady){logNumber("USB HID BOUND id=",r.id);serial("\r\n");}
        if(node->count){logNumber("USB HUB READY id=",r.id);logNumber(" ports=",node->count);logNumber(" depth=",node->depth);serial("\r\n");}
        return true;
    }
    void poll(uint32_t now,bool allowStorage=true){
        if(!host)return;
        if(stage==Remove){if(allowStorage)remove(now);return;}
        if(haltScanning)return;
        if(stage==Disable){
            const auto rc=parent==&root?usbHostApi.portCommand(host,port,USB_PORT_DISABLE):control(parent->ep,0x23,1,1,uint16_t(port),0);
            if(ticket||((rc==USB_BUSY||rc==USB_PENDING)&&int32_t(now-deadline)<0))return;
            if(rc!=USB_OK&&rc!=USB_NO_DEVICE&&rc!=USB_DISCONNECTED){haltScanning=true;serial("USB ENUM ADDRESS ZERO QUARANTINE\r\n");}
            failedPort(now);return;
        }
        if(stage==Idle){
            for(auto* n=root.next;n;n=n->next)for(auto* h=n->hid;h;h=h->next)if(h->active&&h->spec.protocol==1)usbHidInput.tick(h->state,now);
            if(pollHid(now))return;
                        if(int32_t(now-next)<0)return;hidTurn=true;
            if(allowStorage)for(auto* n=root.next;n;n=n->next)if(n->disk&&n->disk->pollMedia(now))return;
            // Round-robin across root and all configured hubs, one port at a time.
            if(!cursor)cursor=&root;
            while(!cursor->count||scanPort>=cursor->count){cursor=cursor->next;if(!cursor)cursor=&root;scanPort=0;}
            parent=cursor;port=++scanPort;stage=ReadStatus;deadline=now+200;
        }
        uint32_t rc=USB_OK;
        switch(stage){
        case ReadStatus:
            rc=portStatus();if(rc==USB_PENDING||rc==USB_BUSY)return;
            if(rc!=USB_OK){if(parent!=&root)beginRemove(parent,true,now);else idle(now);return;}
            // A disconnect/reconnect between polls still sets C_CONNECTION.
            failure=(changes&1)!=0;stage=ClearChanges;return;
        case ClearChanges:
            rc=clearChanges();if(rc==USB_PENDING||rc==USB_BUSY)return;
            if(rc!=USB_OK){reject(now,rc);return;}stage=Act;return;
        case Act:{
            auto& entry=portEntry();
            if(entry.child&&(!(status&USB_PORT_CONNECTED)||failure||!(status&USB_PORT_ENABLED))){beginRemove(entry.child,false,now);return;}
            if(!(status&USB_PORT_CONNECTED)){entry.retry=0;idle(now);return;}
            if(entry.child||(status&USB_PORT_OVERCURRENT)||int32_t(now-entry.retry)<0){idle(now);return;}
            if(parent->depth>=6){entry.retry=now+500;idle(now);return;} // USB topology tier bound.
            stage=Reset;deadline=now+200;return;}
        case Reset:
            rc=parent==&root?usbHostApi.portCommand(host,port,USB_PORT_RESET):control(parent->ep,0x23,3,4,uint16_t(port),0);
            if(rc==USB_BUSY||(parent!=&root&&rc==USB_PENDING)){if(!ticket&&int32_t(now-deadline)>=0)reject(now,USB_TIMEOUT);return;}
            if(rc!=USB_OK&&rc!=USB_PENDING){reject(now,rc);return;}next=now+3;deadline=now+100;stage=WaitReset;return;
        case WaitReset:
            if(int32_t(now-next)<0)return;
            rc=portStatus();if(rc==USB_PENDING||rc==USB_BUSY)return;
            if(rc!=USB_OK){reject(now,rc);return;}
            if(!(status&USB_PORT_CONNECTED)){idle(now);return;}
            if((status&USB_PORT_RESETTING)||!(status&USB_PORT_ENABLED)){
                if(int32_t(now-deadline)>=0)reject(now,USB_TIMEOUT);else next=now+3;return;}
            stage=ClearReset;return;
        case ClearReset:
            rc=clearChanges();if(rc==USB_PENDING||rc==USB_BUSY)return;
            if(rc!=USB_OK){reject(now,rc);return;}stage=Open;return;
        case Open:{
            if(!node){node=static_cast<HubNode*>(alloc(sizeof(HubNode)));if(!node){reject(now,USB_NO_MEMORY);return;}
                *node={};node->parent=parent;node->upstream=port;node->depth=parent->depth+1;node->speed=speed;
                node->packet=speed>=USB_SUPER?512:speed==USB_HIGH?64:8;node->next=root.next;root.next=node;portEntry().child=node;}
            UsbDeviceConfig d{parent->handle,port,speed,node->packet};rc=usbHostApi.openDevice(host,&d,&node->handle);
            if(rc==USB_BUSY)return;if(rc!=USB_OK){reject(now,rc);return;}stage=OpenEp;return;}
        case OpenEp:case Reopen:{
            UsbEndpointConfig e{0,USB_OUT,USB_CONTROL,node->packet,0,0,0};rc=usbHostApi.openEndpoint(node->handle,&e,&node->ep);
            if(rc==USB_BUSY)return;if(rc!=USB_OK){reject(now,rc);return;}
            stage=stage==OpenEp?Read8:Address;return;}
        case Read8:{
            rc=descriptor(8,1);if(rc==USB_PENDING)return;
            if(rc!=USB_OK||actual!=8||data[0]!=18||data[1]!=1){reject(now,rc?rc:USB_IO_ERROR);return;}
            unsigned packet=speed>=USB_SUPER?(data[7]==9?512:0):data[7];
            if(speed>=USB_SUPER?packet!=512:(speed==USB_HIGH?packet!=64:(speed==USB_LOW?packet!=8:(packet!=8&&packet!=16&&packet!=32&&packet!=64)))){reject(now,USB_INVALID);return;}
            if(packet==node->packet){stage=Address;return;}node->packet=packet;stage=CloseEp;return;}
        case CloseEp:
            rc=usbHostApi.closeEndpoint(node->ep);if(rc==USB_BUSY)return;
            if(rc!=USB_OK){reject(now,rc);return;}node->ep=0;stage=Reopen;return;
        case Address:
            rc=usbHostApi.addressDevice(node->handle);addressWaiting=rc==USB_PENDING||rc==USB_BUSY;if(addressWaiting)return;
            if(rc!=USB_OK){reject(now,rc);return;}serial("USB ROOT SET_ADDRESS OK\r\n");stage=Read18;return;
        case Read18:
            rc=descriptor(18,1);if(rc==USB_PENDING)return;
            if(rc!=USB_OK||!usb::identity(data,actual,node->identity)){reject(now,rc?rc:USB_INVALID);return;}
            stage=Config9;return;
        case Config9:
            rc=descriptor(9,2);if(rc==USB_PENDING)return;
            if(rc!=USB_OK||actual!=9||data[1]!=2){reject(now,rc?rc:USB_INVALID);return;}
            configLength=usb::wire16(data+2);if(configLength<9||configLength>sizeof data){reject(now,USB_UNSUPPORTED);return;}stage=ConfigAll;return;
        case ConfigAll:
            rc=descriptor(configLength,2);if(rc==USB_PENDING)return;
            if(rc!=USB_OK||actual!=configLength||!usb::configuration(data,actual,node->identity)){reject(now,rc?rc:USB_INVALID);return;}
                        setupHid=nullptr;
            if(node->identity.cls!=9){
                discoverHid();usb::msc::Interface spec{};
                if(usb::msc::interface(data,actual,node->speed,spec)){
                    auto* d=static_cast<UsbDisk*>(alloc(sizeof(UsbDisk)));
                    if(d){*d={};d->spec=spec;d->ep0=node->ep;d->owner=this;
                        d->drain=[](void* p){return static_cast<RootProbe*>(p)->drainForDisk();};node->disk=d;}
                }
            }
            stage=node->identity.cls==9||setupHid||node->disk?SetConfig:Publish;return;
        case SetConfig:
            rc=control(node->ep,0,9,uint16_t(node->identity.configuration),0,0);if(rc==USB_PENDING)return;
            if(rc!=USB_OK){if(setupHid){setupHid=nullptr;stage=Publish;return;}reject(now,rc);return;}stage=node->identity.cls==9?HubDesc:setupHid?(setupHid->spec.protocol==1?HidProtocol:HidDescriptor):StorageOpen;return;
        case HidDescriptor:{
            auto& h=*setupHid;const unsigned len=h.spec.reportLength;
            if(len&&len<=sizeof data){rc=control(node->ep,0x81,6,0x2200,uint16_t(h.spec.number),uint16_t(len));if(rc==USB_PENDING)return;
                if(rc==USB_OK&&actual==len&&usb::hid::mouseLayout(data,actual,h.layout)&&h.layout.bytes<=h.spec.packet){
                    if(!h.spec.protocol){h.spec.protocol=2;stage=HidOpen;return;}stage=HidProtocol;return;
                }h.layout={};}
            if(h.spec.protocol==2){stage=HidProtocol;return;}nextSetup();return;}
        case HidProtocol:
            rc=control(node->ep,0x21,11,setupHid->layout.bytes?1:0,uint16_t(setupHid->spec.number),0);if(rc==USB_PENDING)return;
            if(rc!=USB_OK){if(setupHid->layout.bytes){setupHid->layout={};return;}nextSetup();return;}stage=setupHid->spec.protocol==1?HidIdle:HidOpen;return;
        case HidIdle:
            rc=control(node->ep,0x21,10,0,uint16_t(setupHid->spec.number),0);if(rc==USB_PENDING)return;
            // SET_IDLE is optional for our state-difference decoder.
            stage=HidOpen;return;
        case HidOpen:{
            const auto& s=setupHid->spec;UsbEndpointConfig e{s.endpoint,USB_IN,USB_INTERRUPT,s.packet,s.interval,0,0};
            rc=usbHostApi.openEndpoint(node->handle,&e,&setupHid->endpoint);if(rc==USB_BUSY)return;
            if(rc==USB_OK){setupHid->active=true;usbHidInput.attach(s.protocol);serial(s.protocol==1?"USB HID KEYBOARD READY\r\n":"USB HID MOUSE READY\r\n");}
            nextSetup();return;}
        case StorageOpen:{
            auto& d=*node->disk;
            if(!d.in){rc=usbHostApi.openEndpoint(node->handle,&d.spec.in,&d.in);if(rc==USB_BUSY)return;if(rc!=USB_OK){stage=Publish;return;}}
            if(!d.out){rc=usbHostApi.openEndpoint(node->handle,&d.spec.out,&d.out);if(rc==USB_BUSY)return;if(rc!=USB_OK){stage=Publish;return;}}
            stage=StorageIdentify;return;}
        case StorageIdentify:{
            if(!allowStorage)return;
            auto& d=*node->disk;
            if(d.identify()){d.mount();serial("USB STORAGE CLASS READY\r\n");}
            else{d.online=false;serial("USB STORAGE IDENTIFY FAILED\r\n");}
            stage=Publish;return;}
        case HubDesc:{
            const bool super=node->speed>=USB_SUPER;rc=control(node->ep,0xa0,6,uint16_t((super?0x2a:0x29)<<8),0,super?12:255);
            if(rc==USB_PENDING)return;usb::HubDescriptor h{};
            if(rc!=USB_OK||!usb::hubDescriptor(data,actual,super,h)){reject(now,rc?rc:USB_INVALID);return;}
            node->ports=static_cast<HubPortEntry*>(alloc(h.ports*sizeof(HubPortEntry)));if(!node->ports){reject(now,USB_NO_MEMORY);return;}
            node->count=h.ports;memset(node->ports,0,h.ports*sizeof(HubPortEntry));node->powerDelay=h.powerDelay;node->characteristics=h.characteristics;
            stage=ConfigureHub;return;}
        case ConfigureHub:
            rc=usbHostApi.configureHub(node->handle,node->count,(node->characteristics>>5)&3,0);
            if(rc==USB_BUSY||rc==USB_PENDING)return;if(rc!=USB_OK){reject(now,rc);return;}
            powerPort=1;stage=node->speed>=USB_SUPER?Depth:Power;return;
        case Depth:
            rc=control(node->ep,0x20,12,uint16_t(node->depth-1),0,0);if(rc==USB_PENDING)return;
            if(rc!=USB_OK){reject(now,rc);return;}stage=Power;return;
        case Power:
            if(powerPort<=node->count&&(node->characteristics&3)<2){
                rc=control(node->ep,0x23,3,8,uint16_t(powerPort),0);if(rc==USB_PENDING)return;if(rc!=USB_OK){reject(now,rc);return;}++powerPort;return;}
            // PIT 100 Hz: round up and add a debounce interval before scanning.
            for(unsigned i=0;i<node->count;++i)node->ports[i].retry=now+(node->powerDelay+9)/10+10;
            stage=Publish;return;
        case Publish:
            if(!publishNode()){reject(now,USB_NO_MEMORY);return;}idle(now);return;
        default:return;
        }
    }
};
struct ProbeNode {ProbeNode* next;RootProbe probe;};ProbeNode* rootProbes=nullptr;
#endif
