/* Bulk-only SCSI class driver. All filesystem calls are serialized by
   StorageGuard; the scheduler defers USB topology changes during a command. */
static bool usbDiskIo=false;
struct DiskIoGuard {
    bool acquired;
    DiskIoGuard():acquired(!usbDiskIo){if(acquired)usbDiskIo=true;}
    ~DiskIoGuard(){if(acquired)usbDiskIo=false;}
};
struct UsbDisk {
    usb::msc::Interface spec{};
    uint32_t ep0=0,in=0,out=0,tag=0,id=0;
    bool online=false,readOnly=true,mounted=false,removable=false,needsProbe=false;
    uint32_t mediaDue=0;
    FatVolume* volumes[BLOCK_SLOTS]{};
    BlockDevice block{};
    void* owner=nullptr;
    bool (*drain)(void*)=nullptr;
    static void wait(){storage_checkpoint(1);__asm { pause }}
    uint32_t transfer(uint32_t endpoint,UsbTransfer& t,uint32_t& actual){
        uint32_t ticket=0;actual=0;
        const auto until=timerTicks()+100;
        uint32_t rc;
        do{rc=usbHostApi.submit(endpoint,&t,&ticket);if(rc==USB_BUSY)wait();}
        while(rc==USB_BUSY&&int32_t(timerTicks()-until)<0);
        if(rc!=USB_OK)return rc;
        UsbCompletion c{};
        // HCD owns the buffer until a terminal completion (including timeout).
        do{rc=usbHostApi.result(ticket,&c);if(rc==USB_PENDING||rc==USB_BUSY)wait();}
        while(rc==USB_PENDING||rc==USB_BUSY);
        actual=c.actual;return rc==USB_OK?c.status:rc;
    }
    uint32_t bulk(uint32_t endpoint,void* p,uint32_t len,bool input,uint32_t& actual){
        UsbTransfer t{};t.buffer=p;t.bytes=len;t.direction=input?USB_IN:USB_OUT;t.timeoutMs=2000;
        return transfer(endpoint,t,actual);
    }
    uint32_t control(uint8_t rt,uint8_t req,uint16_t value,uint16_t index){
        UsbTransfer t{};t.timeoutMs=750;t.direction=USB_OUT;
        t.setup[0]=rt;t.setup[1]=req;t.setup[2]=uint8_t(value);t.setup[3]=uint8_t(value>>8);
        t.setup[4]=uint8_t(index);t.setup[5]=uint8_t(index>>8);uint32_t n;return transfer(ep0,t,n);
    }
    bool clear(uint32_t endpoint,bool input){
        const auto address=(input?spec.in.number|128:spec.out.number);
        return control(2,1,0,uint16_t(address))==USB_OK&&usbHostApi.resetEndpoint(endpoint)==USB_OK;
    }
    void offline(){
        online=false;
        if(auto* r=records.find(id)){r->state=Offline;plugAndPlay.publish();}
    }
    void failed(){
        if(control(0x21,0xff,0,uint16_t(spec.number))!=USB_OK||!clear(in,true)||!clear(out,false))offline();
        serial("USB STORAGE BOT RECOVERY\r\n");
    }
    // 0=success, 1=SCSI check condition, 2=transport failure.
    unsigned command(const uint8_t* cdb,unsigned len,void* data,uint32_t bytes,bool input,uint32_t& done){
        DiskIoGuard hold;done=0;if(!hold.acquired||!online||!drain(owner))return 2;
        uint8_t cbw[31],csw[13];uint32_t n=0,residue=0;uint8_t status=0;
        if(!usb::msc::cbw(cbw,++tag,bytes,input,0,cdb,len))return 2;
        if(bulk(out,cbw,sizeof cbw,false,n)!=USB_OK||n!=sizeof cbw){failed();return 2;}
        if(bytes){
            auto rc=bulk(input?in:out,data,bytes,input,done);
            if(rc==USB_STALL){if(!clear(input?in:out,input)){failed();return 2;}}
            else if(rc!=USB_OK){failed();return 2;}
        }
        auto rc=bulk(in,csw,sizeof csw,true,n);
        if(rc==USB_STALL&&clear(in,true))rc=bulk(in,csw,sizeof csw,true,n);
        if(rc!=USB_OK||!usb::msc::csw(csw,n,tag,bytes,residue,status)||status==2||
            (status==0&&(done!=bytes-residue))){failed();return 2;}
        done=bytes-residue;return status;
    }
    void sense(){
        uint8_t cdb[6]{3,0,0,0,18,0},b[18]{};uint32_t n=0;
        if(command(cdb,6,b,18,true,n)==0&&n>=14){
            logNumber("USB STORAGE SENSE key=",b[2]&15);logNumber(" asc=",b[12]);logNumber(" ascq=",b[13]);serial("\r\n");
            if((b[2]&15)==7)readOnly=true;
            if((b[2]&15)==2||(b[2]&15)==6){needsProbe=true;offline();} // media changed/absent: do not reuse old filesystem
        }
    }
    bool ready(){
        uint8_t cdb[6]{0};uint32_t n;
        return command(cdb,6,nullptr,0,false,n)==0;
    }
    bool identify(){
        online=true;readOnly=true;uint8_t b[36]{},inq[6]{0x12,0,0,0,36,0};uint32_t n=0;
        if(command(inq,6,b,36,true,n)||n<36||(b[0]&31)!=0)return false;
        removable=(b[1]&128)!=0;
        // Unit attention after power-on is common. Consume sense then retry once.
        if(!ready()){sense();online=true;if(!ready())return false;}
        uint8_t cap[16]{0x25};uint64_t sectors=0;uint32_t size=0;
        if(command(cap,10,b,8,true,n)||n!=8)return false;
        if(usb::msc::be32(b)==UINT32_MAX){
            memset(cap,0,sizeof cap);cap[0]=0x9e;cap[1]=0x10;cap[13]=32;
            if(command(cap,16,b,32,true,n)||n<12||!usb::msc::capacity(b,true,sectors,size))return false;
        }else if(!usb::msc::capacity(b,false,sectors,size))return false;
        if(size!=BLOCK_SIZE){logNumber("USB STORAGE UNSUPPORTED SECTOR SIZE ",size);serial("\r\n");return false;}
        // Until MODE SENSE confirms write capability, default to read-only.
        uint8_t mode[6]{0x1a,8,0x3f,0,4,0};
        if(command(mode,6,b,4,true,n)==0&&n>=4)readOnly=(b[2]&128)!=0;
        else sense();
        if(!online)return false;
        block={this,BLOCK_SIZE,sectors,
            [](BlockDevice* d)->int{return static_cast<UsbDisk*>(d->context)->online?0:-1;},
            [](void* p)->unsigned{auto& d=*static_cast<UsbDisk*>(p);return (d.online?0:BLOCK_OFFLINE)|(d.readOnly?BLOCK_READ_ONLY:0);},
            [](void* p,Sector l,uint32_t count,uint8_t* data)->int{return static_cast<UsbDisk*>(p)->io(l,count,data,false);},
            [](void* p,Sector l,uint32_t count,const uint8_t* data)->int{return static_cast<UsbDisk*>(p)->io(l,count,const_cast<uint8_t*>(data),true);},
            [](void* p)->int{return static_cast<UsbDisk*>(p)->sync();}};
        needsProbe=false;mediaDue=timerTicks()+200;return true;
    }
    int io(Sector l,uint32_t count,uint8_t* data,bool write){
        if(!online||(write&&readOnly)||l>=block.sectors||count>block.sectors-l)return -1;
        while(count){
            const uint32_t chunk=count>8?8:count;
            uint8_t cdb[16];const auto len=usb::msc::rw(cdb,write,l,chunk);uint32_t n;
            const auto rc=command(cdb,len,data,chunk*BLOCK_SIZE,!write,n);
            if(rc||n!=chunk*BLOCK_SIZE){if(rc==1)sense();return -1;}
            count-=chunk;l+=chunk;data+=chunk*BLOCK_SIZE;
            storage_checkpoint(0);
        }
        return 0;
    }
    int sync(){
        if(!online)return -1;if(readOnly)return 0;
        uint8_t cdb[10]{0x35};uint32_t n;const auto rc=command(cdb,10,nullptr,0,false,n);
        if(rc==1)sense();return rc?-1:0;
    }
    void mount(){
        partition::Table table{};
        const auto rc=partition::scan(block,table);
        serial("USB PARTITION ");serial(partition::name(table.scheme));serial(rc==partition::Result::Ok?" OK\r\n":" REJECTED\r\n");
        if(rc!=partition::Result::Ok)return;
        for(unsigned j=0;j<table.count;++j){
            const auto& part=table.entries[j];
            if(!partition::fatVolume(block,part))continue;
            unsigned i=2;
            for(;i<BLOCK_SLOTS;++i)if(block_bind_partition(i,&block,part.first,part.count,part.readOnly)==0)break;
            if(i==BLOCK_SLOTS){serial("USB STORAGE NO FREE DRIVE LETTER\r\n");return;}
            auto* memory=alloc(sizeof(FatVolume));
            if(!memory){block_detach(i);return;}
            auto* volume=new(memory) FatVolume(uint8_t(i));
            const auto e=mountRemovable(char('C'+i),*volume);
            if(e!=Error::ok){serial("USB STORAGE MOUNT FAILED ");serial(message(e));serial("\r\n");free(volume);block_detach(i);continue;}
            volumes[i]=volume;mounted=true;char name[]{char('C'+i),0};serial("USB STORAGE MOUNT ");serial(name);logNumber(" sectors=",uint32_t(part.count));logNumber(" readonly=",readOnly||part.readOnly);serial("\r\n");
        }
    }
    // Card readers may remain connected when the medium is changed. Probe
    // removable media only when no filesystem operation owns the storage lock.
    bool pollMedia(uint32_t now){
        if(mounted&&!online){detach();mediaDue=now+200;return true;}
        if(!in||!out||int32_t(now-mediaDue)<0)return false;
        mediaDue=now+200;
        if(online&&removable){
            if(!ready()){sense();if(!online)detach();}
            return true;
        }
        if(!online&&needsProbe){
            if(identify()){
                mount();
                if(auto* r=records.find(id)){r->state=Ready;r->flags|=CapacitySectors;
                    r->capacityLow=uint32_t(block.sectors);r->capacityHigh=uint32_t(block.sectors>>32);plugAndPlay.publish();}
            }else online=false;
            return true;
        }
        return false;
    }
    bool detach(){
        online=false;
        for(unsigned i=2;i<BLOCK_SLOTS;++i)if(volumes[i]){
            const auto e=detachRemovable(char('C'+i));if(e!=Error::ok&&e!=Error::missingDrive)return false;
            if(e==Error::missingDrive)volumes[i]->unmount();
            char name[]{char('C'+i),0};serial("USB STORAGE DETACH ");serial(name);serial("\r\n");
            block_detach(i);free(volumes[i]);volumes[i]=nullptr;
        }
        mounted=false;
        return true;
    }
};
