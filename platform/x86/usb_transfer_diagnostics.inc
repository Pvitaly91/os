// Test-only high-speed transfer client. Compiled only in -UsbDiagnostics builds.
// Uses the public USB controller contract, never raw controller registers.
// The mass-storage fixture runs read-only INQUIRY; no disk writes or mounting.
struct UsbTransferDiagnostic {
    uint32_t dev=0,control=0,in=0,out=0,ticket=0,stage=0,requested=0;
    uint32_t configuration=0,kind=0,speed=0,loops=0;bool xhci=false;UsbEndpointConfig epIn{},epOut{};
    uint8_t data[512]{};
    bool controlRequest(uint8_t requestType,uint8_t request,uint16_t value,uint16_t length,uint16_t index=0){
        UsbTransfer t{};t.buffer=length?data:nullptr;t.bytes=length;t.direction=(requestType&128)?USB_IN:USB_OUT;t.timeoutMs=2000;
        t.setup[0]=requestType;t.setup[1]=request;t.setup[2]=uint8_t(value);t.setup[3]=uint8_t(value>>8);
        t.setup[4]=uint8_t(index);t.setup[5]=uint8_t(index>>8);t.setup[6]=uint8_t(length);t.setup[7]=uint8_t(length>>8);requested=length;
        return usbHostApi.submit(control,&t,&ticket)==USB_OK;
    }
    bool transfer(uint32_t ep,uint32_t count,uint32_t direction,uint32_t timeout=2000){
        UsbTransfer t{};t.buffer=data;t.bytes=count;t.direction=direction;t.timeoutMs=timeout;requested=count;
        return usbHostApi.submit(ep,&t,&ticket)==USB_OK;
    }
    bool start(uint32_t d,uint32_t c,uint32_t sp,bool x){
        *this={};dev=d;control=c;stage=1;speed=sp;xhci=x;
        if(xhci){stage=10;return controlRequest(0x80,6,0x0100,64);} return controlRequest(0x80,6,0x0200,9);
    }
    bool parse(unsigned n){
        if(n<9||data[0]!=9||data[1]!=2)return false;
        configuration=data[5];unsigned pos=0,cls=0;
        while(pos+2<=n){
            unsigned len=data[pos],type=data[pos+1];if(len<2||len>n-pos)return false;
            if(type==4&&len>=9){
                cls=0;if(data[pos+3]==0){
                    if(data[pos+5]==8&&data[pos+6]==6&&data[pos+7]==0x50)cls=1;
                    if(data[pos+5]==3)cls=2;
                }
                if(cls&&!kind){kind=cls;epIn={};epOut={};}
                else if(cls!=kind)cls=0;
            }
            if(type==5&&len>=7&&cls&&cls==kind){
                unsigned addr=data[pos+2],attr=data[pos+3]&3,max=uint32_t(data[pos+4])|(uint32_t(data[pos+5])<<8);
                if(cls==1&&attr==2&&max==(speed>=USB_SUPER?1024u:512u)){
                    UsbEndpointConfig e{addr&15,uint32_t((addr&128)?USB_IN:USB_OUT),USB_BULK,max,0,0,0};
                    if(speed>=USB_SUPER&&pos+len+6<=n&&data[pos+len+1]==48)e.maxBurst=data[pos+len+2]; if(addr&128)epIn=e;else epOut=e;
                }else if(cls==2&&attr==3&&(addr&128)&&max&&max<=512){
                    epIn={addr&15,USB_IN,USB_INTERRUPT,max,data[pos+6],0,0};
                }
            }
            pos+=len;
        }
        return configuration&&epIn.number&&(kind==2||epOut.number);
    }
    void markFailure(){stage=100;}
    bool cleanup(){
        if(ticket){
            if(usbHostApi.cancel(ticket)!=USB_OK)return false;
            UsbCompletion c{};const auto rc=usbHostApi.result(ticket,&c);
            if(rc==USB_PENDING||rc==USB_BUSY)return false;
            ticket=0;
        }
        if(in){if(usbHostApi.closeEndpoint(in)!=USB_OK)return false;in=0;}
        if(out){if(usbHostApi.closeEndpoint(out)!=USB_OK)return false;out=0;}
        return true;
    }
    void detached(){if(ticket){UsbCompletion c{};usbHostApi.result(ticket,&c);}*this={};}
    uint32_t poll(){
        if(stage>=100){if(!cleanup())return USB_PENDING;return stage==101?USB_OK:USB_IO_ERROR;}
        UsbCompletion c{};const auto rc=usbHostApi.result(ticket,&c);
        if(rc==USB_PENDING||rc==USB_BUSY)return USB_PENDING;
        ticket=0;
        if(rc!=USB_OK){markFailure();return USB_PENDING;}
        if(stage==8){
            if(c.status!=USB_CANCELLED){markFailure();return USB_PENDING;}
            serial(xhci?"XHCI DIAG INTERRUPT CANCEL OK\r\n":"EHCI DIAG INTERRUPT CANCEL OK\r\n");stage=101;return USB_PENDING;
        }
        if(c.status!=USB_OK){logNumber(xhci?"XHCI DIAG ERROR stage=":"EHCI DIAG ERROR stage=",stage);logNumber(" status=",c.status);serial("\r\n");markFailure();return USB_PENDING;}
        switch(stage){
        case 10:
            if(c.actual!=18||data[0]!=18||data[1]!=1){markFailure();break;}
            if(++loops<16){if(!controlRequest(0x80,6,0x0100,64))markFailure();break;}
            serial("XHCI DIAG CONTROL SHORT WRAP OK\r\n");stage=1;
            if(!controlRequest(0x80,6,0x0200,9))markFailure();break;
        case 1:{
            if(c.actual!=9||data[1]!=2){markFailure();break;}
            unsigned size=uint32_t(data[2])|(uint32_t(data[3])<<8);
            stage=2;if(size<9||size>sizeof data||!controlRequest(0x80,6,0x0200,uint16_t(size)))markFailure();break;
        }
        case 2:
            if(c.actual!=requested||!parse(c.actual)){markFailure();break;}
            stage=3;if(!controlRequest(0,9,uint16_t(configuration),0))markFailure();break;
        case 3:
            if(c.actual||usbHostApi.openEndpoint(dev,&epIn,&in)!=USB_OK){markFailure();break;}
            if(kind==1){
                if(usbHostApi.openEndpoint(dev,&epOut,&out)!=USB_OK){markFailure();break;}
                // BOT CBW: USBC, tag 0x12345678, 36 bytes IN, INQUIRY(6).
                memset(data,0,31);data[0]=0x55;data[1]=0x53;data[2]=0x42;data[3]=0x43;
                data[4]=0x78;data[5]=0x56;data[6]=0x34;data[7]=0x12;data[8]=36;
                data[12]=0x80;data[14]=6;data[15]=0x12;data[19]=36;
                stage=4;if(!transfer(out,31,USB_OUT))markFailure();
            }else{
                serial(xhci?"XHCI DIAG INTERRUPT WAIT\r\n":"EHCI DIAG INTERRUPT WAIT\r\n");stage=9;
                if(!transfer(in,epIn.maxPacket,USB_IN,10000))markFailure();
            }
            break;
        case 4:
            if(c.actual!=31){markFailure();break;}stage=5;if(!transfer(in,512,USB_IN))markFailure();break;
        case 5:
            if(c.actual!=36||(data[0]&31)!=0){markFailure();break;}
            stage=6;if(!transfer(in,13,USB_IN))markFailure();break;
        case 6:
            if(c.actual!=13||data[0]!=0x55||data[1]!=0x53||data[2]!=0x42||data[3]!=0x53||
                data[4]!=0x78||data[5]!=0x56||data[6]!=0x34||data[7]!=0x12||
                data[8]||data[9]||data[10]||data[11]||data[12]){markFailure();break;}
            serial(xhci?"XHCI DIAG BULK INQUIRY OK\r\n":"EHCI DIAG BULK INQUIRY OK\r\n");stage=101;break;

        case 9:
            if(!c.actual||c.actual>epIn.maxPacket){markFailure();break;}
            serial(xhci?"XHCI DIAG INTERRUPT REPORT OK":"EHCI DIAG INTERRUPT REPORT OK");logNumber(" bytes=",c.actual);serial("\r\n");
            stage=8;if(!transfer(in,epIn.maxPacket,USB_IN,10000)||usbHostApi.cancel(ticket)!=USB_OK)markFailure();
            break;
        default:markFailure();break;
        }
        return USB_PENDING;
    }
};
