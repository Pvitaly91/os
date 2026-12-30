// Shared USB software endpoint and control-transfer sequencing. Hardware backends supply packet(), quiesce(), advance(), finish(), start_job().
static uint32_t open_endpoint(void* ctx,uint32_t d,const UsbEndpointConfig* c,uint32_t* out){
#ifdef USB_ENDPOINT_POLICY
    USB_ENDPOINT_POLICY(c)
#endif
    (void)ctx;unsigned i=0;for(;i<EP_SLOTS;++i)if(!ep[i].used)break;if(i==EP_SLOTS)return USB_NO_MEMORY;
    if(ep[i].used)return USB_BUSY;
    ep[i]=(Endpoint){1,d,c->number,c->type,c->direction,c->maxPacket,c->interval,0,0};*out=i+1;return USB_OK;
}
static uint32_t close_endpoint(void* ctx,uint32_t e){(void)ctx;if(job.active&&job.endpoint==e)return USB_BUSY;ep[e-1]=(Endpoint){0};return USB_OK;}
static uint32_t reset_endpoint(void* ctx,uint32_t e){(void)ctx;if(job.active&&job.endpoint==e)return USB_BUSY;ep[e-1].toggle=ep[e-1].poison=0;return USB_OK;}
static void next_packet(void){
    Endpoint* e=&ep[job.endpoint-1];UsbTransfer* t=&job.transfer;
    if(job.stage==0){packet(PID_SETUP,8,0,t->setup);return;}
    if(job.stage==2){packet(t->direction==USB_IN&&t->bytes?PID_OUT:PID_IN,0,1,0);return;}
    unsigned n=t->bytes-job.actual;if(n>e->packet)n=e->packet;
    packet(t->direction==USB_IN?PID_IN:PID_OUT,n,job.toggle,n?(const uint8_t*)t->buffer+job.actual:0);
}
static uint32_t submit(void* ctx,uint32_t e,uint32_t ticket,const UsbTransfer* t){(void)ctx;return start_job(e,ticket,t,0);}
static uint32_t cancel(void* ctx,uint32_t ticket){(void)ctx;
    if(!job.active||job.internal||job.ticket!=ticket)return USB_INVALID;
    if(!job.finished){if(!quiesce())return USB_BUSY;finish(USB_CANCELLED);}return USB_OK;}
static uint32_t result(void* ctx,uint32_t ticket,UsbCompletion* out){(void)ctx;
    if(!job.active||job.internal||job.ticket!=ticket)return USB_INVALID;
    if(advance()!=USB_OK)return USB_PENDING;
    *out=(UsbCompletion){job.status,job.actual};job.active=0;return USB_OK;}
static uint32_t address_device(void* ctx,uint32_t d){(void)ctx;
    if(dev[d-1].address){if(addressPending==d){if(!expired(ticks(),addressDue))return USB_PENDING;addressPending=0;}return USB_OK;}
    unsigned e=0;for(unsigned i=0;i<EP_SLOTS;++i)if(ep[i].used&&ep[i].device==d&&!ep[i].number){e=i+1;break;}if(!e)return USB_INVALID;
    if(job.active){if(!job.internal||job.endpoint!=e)return USB_BUSY;
        if(advance()!=USB_OK)return USB_PENDING;job.active=0;if(job.status!=USB_OK)return job.status;
        dev[d-1].address=d;addressPending=d;addressDue=ticks()+delay(2);return USB_PENDING;}
    UsbTransfer t={0};t.timeoutMs=1000;t.direction=USB_OUT;t.setup[1]=5;t.setup[2]=(uint8_t)d;
    uint32_t rc=start_job(e,0,&t,1);return rc==USB_OK?USB_PENDING:rc;
}
