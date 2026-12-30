// Freestanding x64 EFI application. No Windows imports or firmware calls
// after a successful ExitBootServices. UEFI uses the Microsoft x64 ABI.
#include "core/boot_info.h"
typedef uint64_t Status;
typedef uint64_t Native;
typedef uint16_t Char16;
typedef void* Handle;
typedef struct {uint32_t a;uint16_t b,c;uint8_t d[8];} Guid;
typedef struct {uint64_t signature;uint32_t revision,headerSize,crc,reserved;} Header;
typedef struct {Header header;void* fn[44];} BootServices;
typedef struct {Guid guid;void* table;} ConfigTable;
typedef struct Text Text;
struct Text {void* reset;Status (*output)(Text*,const Char16*);};
typedef struct {Header header;Char16* vendor;uint32_t revision;Handle inHandle;void* in;
    Handle outHandle;Text* out;Handle errHandle;Text* err;void* runtime;BootServices* boot;
    Native count;ConfigTable* configs;} SystemTable;
typedef struct {uint32_t revision;Handle parent;SystemTable* system;Handle device;} LoadedImage;
typedef struct File File;
struct File {uint64_t revision;Status (*open)(File*,File**,const Char16*,uint64_t,uint64_t);
    Status (*close)(File*);void* del;Status (*read)(File*,Native*,void*);void* write;
    Status (*getPos)(File*,uint64_t*);Status (*setPos)(File*,uint64_t);};
typedef struct Fs Fs;
struct Fs {uint64_t revision;Status (*openVolume)(Fs*,File**);};
typedef struct {uint32_t version,width,height,format;uint32_t masks[4],stride;} GopInfo;
typedef struct {uint32_t maxMode,mode;GopInfo* info;Native infoSize;uint64_t base,size;} GopMode;
typedef struct Gop Gop;
struct Gop {Status (*query)(Gop*,uint32_t,Native*,GopInfo**);Status (*set)(Gop*,uint32_t);void* blt;GopMode* mode;};
typedef struct {uint32_t type,pad;uint64_t base,virt,pages,attributes;} Descriptor;
typedef Status (*Allocate)(uint32_t,uint32_t,Native,uint64_t*);
typedef Status (*Free)(uint64_t,Native);
typedef Status (*GetMap)(Native*,void*,Native*,Native*,uint32_t*);
typedef Status (*HandleProtocol)(Handle,const Guid*,void**);
typedef Status (*LocateProtocol)(const Guid*,void*,void**);
typedef Status (*LocateHandles)(uint32_t,const Guid*,void*,Native*,Handle**);
typedef Status (*FreePool)(void*);
typedef Status (*ExitBoot)(Handle,Native);
#define ERROR_BIT 0x8000000000000000ULL
#define INVALID (ERROR_BIT|2)
#define LOAD_ERROR (ERROR_BIT|1)
#define KERNEL_BASE 0x100000u
#define KERNEL_TOP 0xc0000000u
static const Guid loadedImage={0x5b1b31a1,0x9562,0x11d2,{0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const Guid simpleFs={0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const Guid devicePath={0x09576e91,0x6d3f,0x11d2,{0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const Guid gopGuid={0x9042a9de,0x23dc,0x4a38,{0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};
static const Guid acpi2={0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0,0x80,0xc7,0x3c,0x88,0x81}};
static const Guid acpi1={0xeb9d2d30,0x2d88,0x11d3,{0x9a,0x16,0,0x90,0x27,0x3f,0xc1,0x4d}};
static unsigned char mapBuffer[128*1024];
extern unsigned char transition_start[],transition_end[];
static unsigned char* volatile transitionSource=transition_start;
typedef void (*Transition)(uint32_t entry,uint32_t info,uint32_t stack);

// No CRT; keep the compiler's own memory helpers resolvable.
void* memset(void* dest,int value,Native n){volatile unsigned char* p=dest;while(n--)*p++=(unsigned char)value;return dest;}
void* memcpy(void* dest,const void* src,Native n){volatile unsigned char* p=dest;const unsigned char* q=src;while(n--)*p++=*q++;return dest;}
static int equal(const void* a,const void* b,Native n){const unsigned char *p=a,*q=b;while(n--)if(*p++!=*q++)return 0;return 1;}
static int nonzero(const unsigned char* p,Native n){while(n--)if(*p++)return 1;return 0;}
// A GPT HD device-path node has a 16-byte partition GUID at offset 24.
// Require a terminal HD node and retain the complete physical-device prefix.
static int gptPath(BootServices* b,Handle handle,const unsigned char** path,Native* prefix,const unsigned char** id){
    const unsigned char* p=0;
    if(((HandleProtocol)b->fn[16])(handle,&devicePath,(void**)&p)||!p)return 0;
    for(Native off=0;off<4092;){
        const unsigned char* node=p+off;
        unsigned length=node[2]|((unsigned)node[3]<<8);
        if(length<4||length>4096-off)return 0;
        if(node[0]==4&&node[1]==1){
            if(length!=42||off+length+4>4096||node[40]!=2||node[41]!=2||
               node[42]!=0x7f||node[43]!=0xff||node[44]!=4||node[45]!=0||
               !nonzero(node+24,16))return 0;
            *path=p;*prefix=off;*id=node+24;return 1;
        }
        if(node[0]==0x7f)return 0;
        off+=length;
    }
    return 0;
}
static int openSystemVolume(BootServices* b,Handle source,File** root,uint8_t target[16]){
    const unsigned char *sourcePath=0,*sourceId=0;Native sourcePrefix=0;
    // Old SFD boot profile: the kernel and EFI loader live on the same volume.
    if(!gptPath(b,source,&sourcePath,&sourcePrefix,&sourceId))return 1;
    File* config=0;BootTarget record;Native n=sizeof record;uint64_t length=0;
    if((*root)->open(*root,&config,L"\\EFI\\OS\\SYSTEM.ID",1,0)||!config)return 0;
    int valid=!config->setPos(config,~0ULL)&&!config->getPos(config,&length)&&length==sizeof record&&
       !config->setPos(config,0)&&!config->read(config,&n,&record)&&n==sizeof record&&
       equal(record.magic,OS_BOOT_TARGET_MAGIC,8)&&nonzero(record.partition,16)&&!equal(record.partition,sourceId,16);
    config->close(config);
    if(!valid)return 0;
    Native count=0;Handle* handles=0;Handle match=0;unsigned matches=0;
    if(((LocateHandles)b->fn[36])(2,&simpleFs,0,&count,&handles)||!handles)return 0;
    for(Native i=0;i<count;++i){
        const unsigned char *p=0,*id=0;Native prefix=0;
        if(gptPath(b,handles[i],&p,&prefix,&id)&&prefix==sourcePrefix&&
           equal(p,sourcePath,prefix)&&equal(id,record.partition,16)){match=handles[i];++matches;}
    }
    ((FreePool)b->fn[6])(handles);
    if(matches!=1)return 0;
    Fs* fs=0;File* systemRoot=0;
    if(((HandleProtocol)b->fn[16])(match,&simpleFs,(void**)&fs)||!fs||fs->openVolume(fs,&systemRoot)||!systemRoot)return 0;
    (*root)->close(*root);*root=systemRoot;memcpy(target,record.partition,16);return 1;
}
static uint32_t word(const unsigned char* p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void say(SystemTable* s,const Char16* message){if(s->out&&s->out->output)s->out->output(s->out,message);}
static uint32_t findRsdp(SystemTable* s){
    uint32_t legacy=0;
    for(Native i=0;i<s->count;i++){
        ConfigTable* c=&s->configs[i];Native address=(Native)c->table;
        if(!address||address>0xffffffffu)continue;
        if(equal(&c->guid,&acpi2,sizeof(Guid)))return (uint32_t)address;
        if(equal(&c->guid,&acpi1,sizeof(Guid)))legacy=(uint32_t)address;
    }return legacy;
}
static int usableGop(GopInfo* i){return i&&i->format==1&&i->width>=640&&i->height>=400&&i->width<=4096&&i->height<=2160&&i->stride>=i->width&&i->stride<=8192;}
static int chooseDisplay(BootServices* b,BootFramebuffer* out){
    Gop* g=0;if(((LocateProtocol)b->fn[37])(&gopGuid,0,(void**)&g)||!g||!g->mode)return 0;
    unsigned best=0xffffffffu,score=0;
    for(unsigned i=0;i<g->mode->maxMode;i++){
        Native n=0;GopInfo* p=0;
        if(g->query(g,i,&n,&p))continue;
        if(n>=sizeof(GopInfo)&&usableGop(p)){
            // Prefer 1600x900, then 1024x768/800x600; retain other safe modes.
            unsigned rank=p->width==1600&&p->height==900?4:p->width==1024&&p->height==768?3:p->width==800&&p->height==600?2:1;
            if(rank>score){score=rank;best=i;}
        }
        if(p)((FreePool)b->fn[6])(p);
    }
    if(best==0xffffffffu||g->set(g,best)||!usableGop(g->mode->info))return 0;
    GopMode* m=g->mode;GopInfo* i=m->info;
    uint64_t bytes=(uint64_t)i->stride*i->height*4;
    if(m->base<0x100000u||m->base>0xffffffffu||(m->base&4095)||bytes>m->size||bytes>0xffffffffu||m->base+bytes>0x100000000ULL)return 0;
    // The IA-32 private/alias window cannot be identity-mapped as MMIO.
    if(m->base<0xf0000000ULL&&m->base+bytes>0xc0000000ULL)return 0;
    out->base=(uint32_t)m->base;out->bytes=(uint32_t)bytes;out->width=i->width;out->height=i->height;out->pitch=i->stride*4;
    return 1;
}
static int convert(BootInfo* info,Native bytes,Native stride){
    if(stride<sizeof(Descriptor)||!bytes||bytes%stride)return 0;
    info->map.signature=0;info->map.count=0;
    for(Native off=0;off<bytes;off+=stride){
        Descriptor d;memcpy(&d,mapBuffer+off,sizeof d);
        if(!boot_append_range(&info->map,d.base,d.pages,boot_range_type(d.type,d.attributes)))return 0;
    }
    // Keep even misclassified framebuffer pages outside the RAM allocator.
    if(!boot_append_range(&info->map,info->framebuffer.base,(info->framebuffer.bytes+4095ULL)/4096,2))return 0;
    info->map.signature=OS_BOOT_MAP_SIGNATURE;return info->map.count!=0;
}
Status efi_main(Handle image,SystemTable* system){
    BootServices* b=system->boot;LoadedImage* loaded=0;Fs* fs=0;File *root=0,*file=0;
    uint64_t bytes=0,addr=KERNEL_BASE;Native pages=0,n;Status status=LOAD_ERROR;uint8_t target[16]={0};
    ((Status (*)(Native,uint64_t,Native,const Char16*))b->fn[29])(0,0,0,0);
    say(system,L"OS UEFI x64 loader\r\n");
    if(((HandleProtocol)b->fn[16])(image,&loadedImage,(void**)&loaded)||!loaded||
       ((HandleProtocol)b->fn[16])(loaded->device,&simpleFs,(void**)&fs)||!fs||fs->openVolume(fs,&root)||
       !openSystemVolume(b,loaded->device,&root,target)||
       root->open(root,&file,L"\\OS\\kernel.bin",1,0))goto failed;
    if(file->setPos(file,~0ULL)||file->getPos(file,&bytes)||file->setPos(file,0)||bytes<=4096||
       (bytes&4095)||bytes>KERNEL_TOP-KERNEL_BASE-OS_BOOT_EXTRA_BYTES)goto failed;
    pages=(bytes+OS_BOOT_EXTRA_BYTES)/4096;
    if(((Allocate)b->fn[2])(2,1,pages,&addr)) {pages=0;goto failed;}
    n=bytes;
    if(file->read(file,&n,(void*)addr)||n!=bytes)goto failed;
    file->close(file);file=0;root->close(root);root=0;
    unsigned char* kernel=(unsigned char*)addr;
    uint32_t entry=word(kernel+8),writable=word(kernel+16),sum=0;
    if(word(kernel)!=0x3233534fu||word(kernel+4)!=bytes||writable<8192||writable>bytes||(writable&4095)||
       entry<KERNEL_BASE+4096||entry>=KERNEL_BASE+writable)goto failed;
    for(Native i=0;i<bytes;i+=4)sum+=word(kernel+i);
    if(sum)goto failed;
    BootInfo* info=(BootInfo*)(addr+bytes);memset(info,0,OS_BOOT_EXTRA_BYTES);
    info->magic=OS_BOOT_MAGIC;info->bytes=sizeof *info;info->reservedEnd=(uint32_t)(addr+bytes+OS_BOOT_EXTRA_BYTES);info->rsdp=findRsdp(system);
    memcpy(info->systemPartition,target,16);
    if(!chooseDisplay(b,&info->framebuffer))goto failed;
    Native codeBytes=(Native)(transition_end-transition_start);
    if(!codeBytes||codeBytes>4096||sizeof(*info)>4096)goto failed;
    void* code=(void*)(addr+bytes+4096);memcpy(code,transitionSource,codeBytes);
    say(system,L"OS: starting verified kernel\r\n");
    // No allocations or protocol calls between GetMemoryMap and ExitBootServices.
    for(unsigned attempt=0;attempt<4;attempt++){
        Native count=sizeof mapBuffer,key=0,stride=0;uint32_t version=0;
        if(((GetMap)b->fn[4])(&count,mapBuffer,&key,&stride,&version)||count>sizeof mapBuffer||!convert(info,count,stride)){
            if(!attempt)goto failed;break;
        }
        status=((ExitBoot)b->fn[26])(image,key);
        if(!status){((Transition)code)(entry,(uint32_t)(Native)info,info->reservedEnd);for(;;){}}
        if(status!=INVALID)break;
    }
    // Firmware may have partially exited; do not call any other service.
    for(;;){}
failed:
    if(file)file->close(file);if(root)root->close(root);
    if(pages)((Free)b->fn[3])(addr,pages);
    say(system,L"OS UEFI boot failed (kernel, RAM, map or GOP)\r\n");return LOAD_ERROR;
}
