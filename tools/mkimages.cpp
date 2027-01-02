#include "host/image.hpp"
#include "x86/modules.hpp"
#include "core/provider_config.hpp"
#include "core/boot_info.h"
#include "core/uifx.h"
#include "storage/partition.hpp"
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>
#include <stdexcept>
#include <random>
#include <array>
#include "ff.h"
#include "diskio.h"

static_assert(FF_USE_MKFS == 1);
static constexpr const char hello[] =
    "Hello from OS!\r\nThis file lives on C: (FAT32).\r\n"
    "Try F5 to copy it to D: (exFAT).\r\n";
static bool storeFile(const char* path, const void* bytes, UINT length) {
    FIL f;
    UINT n;
    if (f_open(&f, path, FA_CREATE_NEW | FA_WRITE) != FR_OK) return false;
    auto r = f_write(&f, bytes, length, &n);
    return f_close(&f) == FR_OK && r == FR_OK && n == length;
}
static bool seed(const char* path, const char* text) {
    return storeFile(path,text,(UINT)std::strlen(text));
}

namespace fs = std::filesystem;
using Bytes = std::vector<BYTE>;
static constexpr size_t SystemVolumeBytes=128u*1024*1024;
static Bytes input(const fs::path& file,size_t limit=0x50000) {
    std::ifstream stream(file,std::ios::binary);
    if (!stream || fs::file_size(file)>limit) throw std::runtime_error("missing or large input file");
    Bytes data(std::istreambuf_iterator<char>(stream), {});
    if (data.empty() || data.size()!=fs::file_size(file)) throw std::runtime_error("short input");
    return data;
}
static unsigned le(const BYTE* p, unsigned n=4) {
    unsigned v=0;
    for(unsigned i=0;i<n;++i) v|=unsigned(p[i])<<(i*8);
    return v;
}
static std::string installedPath(const os::module::Spec& spec) {
    std::string path="0:/OS/";
    switch(os::module::location(spec.id)) {
    case os::module::Folder::DRIVERS:path+="Drivers";break;
    case os::module::Folder::APPS:path+="Apps";break;
    case os::module::Folder::SETTINGS:path+="Apps/Settings";break;
    case os::module::Folder::SYSTEM:path+="System";break;
    case os::module::Folder::TOOLS:path+="Tools";break;
    case os::module::Folder::LIBS:path+="Libs";break;
    case os::module::Folder::FILETYPES:path+="Libs/FileTypes";break;
    default:throw std::runtime_error("invalid module folder");
    }
    char name[13];os::module::diskFilename(spec.id,name);
    return path+"/"+name;
}
static constexpr const char* iconNames[]={
#define UI_ICON(id,name) name,
#include "core/ui_icons.def"
#undef UI_ICON
};
static_assert(sizeof(iconNames)/sizeof(*iconNames)==UIFX_RESOURCE_COUNT);
struct SystemFiles {
    Bytes boot, kernel, version;
    std::vector<Bytes> modules;
    Bytes settings,assoc,apps,drivers;
    Bytes providerConfigs[os::app::config::PartCount];
    Bytes photo, demo[3];
    Bytes efi;
    std::vector<Bytes> icons;
    bool populateDemo() const {
        const char* paths[]={"0:/Photos/Lake.bmp","0:/Photos/Mountain-lake.png","0:/Photos/Wildflowers.jpg"};
        if(f_mkdir("0:/Apps")!=FR_OK || f_mkdir("0:/Photos")!=FR_OK ||
           !storeFile("0:/Apps/Photo.app",photo.data(),UINT(photo.size())))return false;
        for(unsigned i=0;i<3;++i)if(!storeFile(paths[i],demo[i].data(),UINT(demo[i].size())))return false;
        return true;
    }
    void loadModules(const fs::path& folder) {
        for (const auto& spec : os::module::all) {
            auto data=input(folder/spec.name,spec.capacity()<SystemVolumeBytes?spec.capacity():SystemVolumeBytes);
            if (!os::module::valid(spec,data.data(),data.size()))
                throw std::runtime_error(std::string("bad system component: ")+spec.name);
            modules.push_back(std::move(data));
        }
    }
    bool valid() const {
        if (boot.size()!=5*512 || le(boot.data(),3)!=0x9058eb ||
            le(boot.data()+510,2)!=0xaa55 || kernel.size()<=4096 || kernel.size()%512 ||
            kernel.size()>os::module::KernelLimit ||
            std::memcmp(kernel.data(),"OS32",4) || le(kernel.data()+4)!=kernel.size() ||
            le(kernel.data()+8)<os::module::KernelBase+4096 || le(kernel.data()+8)>=os::module::KernelBase+kernel.size()) return false;
        unsigned sum=0;
        for(size_t i=0;i<kernel.size();i+=4) sum+=le(kernel.data()+i);
        return sum==0;
    }
    bool populate(bool includeEfi=true) const {
        constexpr BYTE flags=AM_SYS|AM_HID|AM_RDO;
        if(includeEfi&&!efi.empty()&&(f_mkdir("0:/EFI")!=FR_OK||f_mkdir("0:/EFI/BOOT")!=FR_OK||
            !storeFile("0:/EFI/BOOT/BOOTX64.EFI",efi.data(),UINT(efi.size()))||
            f_chmod("0:/EFI/BOOT/BOOTX64.EFI",flags,flags)!=FR_OK))return false;
        if (!(f_mkdir("0:/OS")==FR_OK &&
            storeFile("0:/OS/kernel.bin",kernel.data(),(UINT)kernel.size()) &&
            storeFile("0:/OS/version.txt",version.data(),(UINT)version.size()) &&
            f_chmod("0:/OS/KERNEL.BIN",flags,flags)==FR_OK &&
            f_chmod("0:/OS/VERSION.TXT",AM_SYS|AM_RDO,flags)==FR_OK &&
            f_chmod("0:/OS",AM_SYS|AM_HID,flags)==FR_OK)) return false;
        for (auto dir : {"0:/OS/Drivers","0:/OS/Apps","0:/OS/System","0:/OS/Tools","0:/OS/Libs","0:/OS/Libs/FileTypes","0:/OS/Configs"}) {
            if (f_mkdir(dir)!=FR_OK || f_chmod(dir,AM_SYS,flags)!=FR_OK) return false;
        }
        if(!icons.empty()){
            if(f_mkdir("0:/OS/Icons")!=FR_OK||f_chmod("0:/OS/Icons",AM_SYS,flags)!=FR_OK)return false;
            for(unsigned k=0;k<icons.size();++k){
                const auto path=std::string("0:/OS/Icons/")+iconNames[k];
                if(!storeFile(path.c_str(),icons[k].data(),UINT(icons[k].size())))return false;
            }
        }
        size_t i=0;bool settingsDir=false;
        for (const auto& spec : os::module::all) {
            if(os::module::settingsProvider(spec.id) && !settingsDir){
                if(f_mkdir("0:/OS/Apps/Settings")!=FR_OK || f_chmod("0:/OS/Apps/Settings",AM_SYS,flags)!=FR_OK)return false;
                settingsDir=true;
            }
            const auto& bytes=modules.at(i++);
            const auto path=installedPath(spec);
            if (!storeFile(path.c_str(),bytes.data(),(UINT)bytes.size()) ||
                f_chmod(path.c_str(),AM_SYS|AM_RDO,flags)!=FR_OK) return false;
        }
        for(unsigned i=0;i<os::app::config::PartCount;++i){
            const auto path=std::string("0:/OS/Configs/")+os::app::config::names[i];const auto& data=providerConfigs[i];
            if(!storeFile(path.c_str(),data.data(),(UINT)data.size()))return false;
        }
        return (drivers.empty()||storeFile("0:/OS/Configs/drivers.cfg",drivers.data(),(UINT)drivers.size())) && (apps.empty()||storeFile("0:/OS/Configs/apps.cfg",apps.data(),(UINT)apps.size())) && storeFile("0:/OS/Configs/assoc.cfg",assoc.data(),(UINT)assoc.size()) && storeFile("0:/OS/Configs/settings.cfg",settings.data(),(UINT)settings.size()) &&
            f_mkdir("0:/Desktop")==FR_OK &&
            seed("0:/Desktop/Files.lnk","OSLINK1\nC:\\OS\\Apps\\files.app\n") &&
            seed("0:/Desktop/Editor.lnk","OSLINK1\nC:\\OS\\Apps\\editor.app\n") &&
            seed("0:/Desktop/Settings.lnk","OSLINK1\nC:\\OS\\Apps\\settings.app\n");
    }
    // Only after FatFs unmount, on the just-created SFD. Never touch FSInfo (1,7).
    bool install() const {
        BYTE vbr[512], backup[512];
        if (disk_read(0,vbr,0,1)!=RES_OK || disk_read(0,backup,6,1)!=RES_OK ||
            std::memcmp(vbr,backup,512) || le(vbr+510,2)!=0xaa55 || le(vbr+11,2)!=512 ||
            vbr[13]!=1 || le(vbr+14,2)!=32 || vbr[16]!=1 || le(vbr+28)!=0 ||
            le(vbr+32)!=0x40000 || le(vbr+36)<2048 || le(vbr+36)>4096 ||
            le(vbr+48,2)!=1 || le(vbr+50,2)!=6 || std::memcmp(vbr+82,"FAT32   ",8)) return false;
        std::memcpy(vbr,boot.data(),3);
        std::memcpy(vbr+90,boot.data()+90,420);
        return disk_write(0,boot.data()+512,8,4)==RES_OK &&
               disk_write(0,vbr,6,1)==RES_OK && disk_write(0,vbr,0,1)==RES_OK &&
               disk_ioctl(0,CTRL_SYNC,nullptr)==RES_OK;
    }
};

// A test service must carry the exact same module identity and valid relocations.
// Replacement is possible only in the private seed copy created below.
static bool replaceService(const os::module::Spec& spec,const fs::path& source) {
    const auto bytes=input(source,spec.capacity()<SystemVolumeBytes?spec.capacity():SystemVolumeBytes);
    if(!os::module::valid(spec,bytes.data(),bytes.size()))return false;
    const auto path=installedPath(spec);
    if(f_chmod(path.c_str(),0,AM_RDO)!=FR_OK || f_unlink(path.c_str())!=FR_OK ||
        !storeFile(path.c_str(),bytes.data(),(UINT)bytes.size()) ||
        f_chmod(path.c_str(),AM_SYS|AM_RDO,AM_SYS|AM_HID|AM_RDO)!=FR_OK)return false;
    return true;
}

// Never patch a production image or weaken module validation. Validate the
// original library first, then inject one fault on the private FAT32 copy.
static bool uiFixture(const char* fault) {
    constexpr auto cfg="0:/OS/Configs/other.cfg";
    if(!std::strcmp(fault,"readonly"))return f_chmod(cfg,AM_RDO,AM_RDO)==FR_OK;
    if(f_unlink(cfg)!=FR_OK || !seed(cfg,"Version=1\nAccent=0\nStartGraphics=0\nStartupTheme=0\nEnhancedUI=1\n"))return false;
    if(!std::strncmp(fault,"icon-",5)){
        constexpr auto icon="0:/OS/Icons/drive.svg";
        if(!std::strcmp(fault,"icon-default"))return true;
        if(f_unlink(icon)!=FR_OK)return false;
        if(!std::strcmp(fault,"icon-missing"))return true;
        if(!std::strcmp(fault,"icon-invalid"))return seed(icon,"not an SVG");
        if(!std::strcmp(fault,"icon-custom"))return seed(icon,
            "<svg viewBox=\"0 0 24 24\"><path fill-rule=\"evenodd\" d=\"M2 2 H22 V22 H2 Z\"/></svg>");
        return false;
    }
    const auto& spec=*os::module::find(os::module::Id::UiFx);
    const auto path=installedPath(spec);
    FILINFO info{};
    if(f_stat(path.c_str(),&info)!=FR_OK || !info.fsize || info.fsize>spec.capacity())return false;
    Bytes image(size_t(info.fsize));
    FIL file{};UINT n=0;
    if(f_open(&file,path.c_str(),FA_READ)!=FR_OK)return false;
    const auto result=f_read(&file,image.data(),UINT(image.size()),&n);
    if(f_close(&file)!=FR_OK || result!=FR_OK || n!=image.size() ||
       !os::module::valid(spec,image.data(),image.size()))return false;
    if(f_chmod(path.c_str(),0,AM_RDO)!=FR_OK || f_unlink(path.c_str())!=FR_OK)return false;
    if(!std::strcmp(fault,"missing"))return f_stat(path.c_str(),&info)==FR_NO_FILE;
    if(!std::strcmp(fault,"abi")){
        // Keep the sum valid to isolate rejection of the module ABI.
        const auto adjust=[&](unsigned field,uint32_t delta){
            const uint32_t value=os::module::word(image.data(),field)+delta;
            for(unsigned j=0;j<4;++j)image[field*4+j]=BYTE(value>>(j*8));
        };
        adjust(os::module::Version,1);adjust(os::module::Checksum,UINT32_MAX);
    }else if(!std::strcmp(fault,"checksum"))image[os::module::Checksum*4]^=1;
    else return false;
    return !os::module::valid(spec,image.data(),image.size()) &&
           storeFile(path.c_str(),image.data(),UINT(image.size())) &&
           f_chmod(path.c_str(),AM_SYS|AM_RDO,AM_SYS|AM_HID|AM_RDO)==FR_OK;
}

// Test-only changes occur on a new, exclusive copy of the test seed.
static bool fixture(bool missing,bool noManager,bool noEditor,bool noConio,bool noTui,bool noDisplay,bool noWm,const os::module::Spec* service,const fs::path& source,const char* uiFault) {
    host::Image img;
    FATFS volume{};
    if (!img.open(host::Disk::fat32,false) || block_bind(0,&img.device) ||
        f_mount(&volume,"0:",1)!=FR_OK || volume.fs_type!=FS_FAT32 || volume.volbase!=0) return false;
    FILINFO info{};
    if (f_stat("0:/OS/KERNEL.BIN",&info)!=FR_OK || !(info.fattrib & AM_SYS)) return false;
    if (uiFault) {
        if(!uiFixture(uiFault))return false;
    } else if (service) {
        if(!replaceService(*service,source))return false;
    } else if (missing) {
        if (f_rename("0:/OS/KERNEL.BIN","0:/OS/KERNEL.OFF")!=FR_OK ||
            f_stat("0:/OS/KERNEL.BIN",&info)!=FR_NO_FILE ||
            f_stat("0:/OS/KERNEL.OFF",&info)!=FR_OK) return false;
    } else if (noConio) {
        if (f_rename("0:/OS/LIBS/CONIO.LIB","0:/OS/LIBS/CONIO.OFF")!=FR_OK ||
            f_stat("0:/OS/LIBS/CONIO.LIB",&info)!=FR_NO_FILE ||
            f_stat("0:/OS/LIBS/CONIO.OFF",&info)!=FR_OK) return false;
    } else if (noTui) {
        if (f_rename("0:/OS/LIBS/TUI.LIB","0:/OS/LIBS/TUI.OFF")!=FR_OK ||
            f_stat("0:/OS/LIBS/TUI.LIB",&info)!=FR_NO_FILE ||
            f_stat("0:/OS/LIBS/TUI.OFF",&info)!=FR_OK) return false;
    } else if (noEditor) {
        if (f_rename("0:/OS/APPS/EDITOR.APP","0:/OS/APPS/EDITOR.OFF")!=FR_OK ||
            f_stat("0:/OS/APPS/EDITOR.APP",&info)!=FR_NO_FILE ||
            f_stat("0:/OS/APPS/EDITOR.OFF",&info)!=FR_OK) return false;
    } else if (noDisplay) {
        if (f_rename("0:/OS/SYSTEM/DISPLAY.APP","0:/OS/SYSTEM/DISPLAY.OFF")!=FR_OK ||
            f_stat("0:/OS/SYSTEM/DISPLAY.APP",&info)!=FR_NO_FILE ||
            f_stat("0:/OS/SYSTEM/DISPLAY.OFF",&info)!=FR_OK) return false;
    } else if (noWm) {
        if (f_rename("0:/OS/SYSTEM/WINMGR.APP","0:/OS/SYSTEM/WINMGR.OFF")!=FR_OK ||
            f_stat("0:/OS/SYSTEM/WINMGR.APP",&info)!=FR_NO_FILE ||
            f_stat("0:/OS/SYSTEM/WINMGR.OFF",&info)!=FR_OK) return false;
    } else if (noManager) {
        if (f_rename("0:/OS/APPS/FILES.APP","0:/OS/APPS/FILES.OFF")!=FR_OK ||
            f_stat("0:/OS/APPS/FILES.APP",&info)!=FR_NO_FILE ||
            f_stat("0:/OS/APPS/FILES.OFF",&info)!=FR_OK) return false;
    } else {
        if (f_mkdir("0:/PAGES")!=FR_OK) return false;
        for (int n=1;n<=16;++n) {
            char path[40];
            std::snprintf(path,sizeof path,"0:/PAGES/ITEM%02d.TXT",n);
            if (!seed(path,"paging test\r\n")) return false;
        }
        if (!seed("0:/PAGES/Long file name beyond the first screen.txt","page two\r\n")) return false;
    }
    if (disk_ioctl(0,CTRL_SYNC,nullptr)!=RES_OK || f_mount(nullptr,"0:",0)!=FR_OK) return false;
    block_detach(0);
    return img.close();
}

// Format only a newly created file in a newly created directory. No reformat path.
static bool make(host::Disk disk, BYTE fmt, BYTE expected, DWORD cluster, const SystemFiles* os=nullptr,const SystemFiles* demos=nullptr,unsigned wal=0) {
    host::Image img;
    if (!img.open(disk, true)) return false;
    const unsigned tail=wal==3?BLOCK_WAL3_TAIL:wal==2?BLOCK_WAL2_TAIL:BLOCK_WAL_TAIL;
    if(wal)img.device.sectors-=tail;
    if(block_bind(0,&img.device))return false;
    MKFS_PARM options{(BYTE)(FM_SFD | fmt), 1, 1, 512, cluster};
    BYTE work[8192];
    FRESULT r = f_mkfs("0:", &options, work, sizeof(work));
    FATFS fs{};
    if (r == FR_OK) r = f_mount(&fs, "0:", 1);
    std::printf("%s: result=%d type=%u expected=%u start=%llu\n",
        host::names[(unsigned)disk], (int)r, (unsigned)fs.fs_type, (unsigned)expected,
        (unsigned long long)fs.volbase);
    if (r != FR_OK || fs.fs_type != expected || fs.volbase != 0) return false;
    if (expected == FS_FAT32 && (!seed("0:/HELLO.TXT", hello) ||
        !seed(u8"0:/Привіт.txt", u8"Привіт, світе!\r\n"))) return false;
    if ((expected == FS_FAT12 || expected == FS_FAT16) &&
        !seed("0:/LEGACY.TXT", expected == FS_FAT12 ? "FAT12" : "FAT16")) return false;
    if (os && !os->populate()) return false;
    if (demos && !demos->populateDemo()) return false;
    if (disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK || f_mount(nullptr, "0:", 0) != FR_OK)
        return false;
    if (os && !os->install()) return false;
    block_detach(0);
    if(wal){img.device.sectors+=tail;if(wal==3?block_wal3_provision(&img.device):wal==2?block_wal2_provision(&img.device):block_wal_provision(&img.device))return false;}
    return img.close();
}

// Standard GPT profile: 1 MiB alignment, separate 64 MiB FAT32 ESP and
// 128 MiB system volume, ending with space for the backup GPT.
namespace esp {
constexpr Sector EspFirst=2048,EspCount=64*2048,SystemFirst=EspFirst+EspCount,SystemCount=128*2048,
    DiskSectors=SystemFirst+SystemCount+2048;
constexpr BYTE EspType[]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b};
constexpr BYTE DataType[]={0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7};
using Guid=std::array<BYTE,16>;
Guid guid(){
    std::random_device random;Guid r{};for(auto& byte:r)byte=BYTE(random());
    r[7]=BYTE((r[7]&15)|0x40);r[8]=BYTE((r[8]&63)|0x80);return r;
}
void put(BYTE* p,uint64_t value,unsigned n){for(unsigned i=0;i<n;++i)p[i]=BYTE(value>>(8*i));}
uint32_t crc(const BYTE* p,size_t n){
    uint32_t c=~0u;while(n--){c^=*p++;for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);}
    return ~c;
}
void entry(BYTE* p,const BYTE* type,const Guid& id,Sector first,Sector count,const char* name){
    memcpy(p,type,16);memcpy(p+16,id.data(),16);put(p+32,first,8);put(p+40,first+count-1,8);
    for(unsigned i=0;name[i]&&i<36;++i)put(p+56+2*i,BYTE(name[i]),2);
}
void header(BYTE* b,Sector current,Sector other,Sector array,const Guid& disk,uint32_t entriesCrc){
    memcpy(b,"EFI PART",8);put(b+8,0x10000,4);put(b+12,92,4);put(b+24,current,8);put(b+32,other,8);
    put(b+40,34,8);put(b+48,DiskSectors-34,8);memcpy(b+56,disk.data(),16);
    put(b+72,array,8);put(b+80,128,4);put(b+84,128,4);put(b+88,entriesCrc,4);put(b+16,crc(b,92),4);
}
bool table(BlockDevice& d,const Guid& esp,const Guid& sys,const Guid& disk){
    BYTE mbr[512]{},primary[512]{},backup[512]{},entries[128*128]{};
    auto* p=mbr+446;p[2]=2;p[4]=0xee;p[5]=p[6]=p[7]=0xff;
    put(p+8,1,4);put(p+12,DiskSectors-1,4);mbr[510]=0x55;mbr[511]=0xaa;
    entry(entries,EspType,esp,EspFirst,EspCount,"EFI System Partition");
    entry(entries+128,DataType,sys,SystemFirst,SystemCount,"OS System");
    auto c=crc(entries,sizeof entries);
    header(primary,1,DiskSectors-1,2,disk,c);header(backup,DiskSectors-1,1,DiskSectors-33,disk,c);
    return !d.write(d.context,0,1,mbr)&&!d.write(d.context,1,1,primary)&&
        !d.write(d.context,2,32,entries)&&!d.write(d.context,DiskSectors-33,32,entries)&&
        !d.write(d.context,DiskSectors-1,1,backup)&&!d.sync(d.context);
}
bool begin(BlockDevice& d,Sector first,Sector count,FATFS& fs){
    if(block_bind_partition(0,&d,first,count,0))return false;
    MKFS_PARM options{BYTE(FM_SFD|FM_FAT32),1,1,512,512};BYTE work[8192];
    return f_mkfs("0:",&options,work,sizeof work)==FR_OK&&f_mount(&fs,"0:",1)==FR_OK&&fs.fs_type==FS_FAT32&&fs.volbase==0;
}
bool finish(Sector first){
    if(f_mount(nullptr,"0:",0)!=FR_OK)return false;
    // BPB_HiddSec records the physical offset, in both primary and backup VBR.
    BYTE vbr[512],backup[512];
    if(disk_read(0,vbr,0,1)!=RES_OK||disk_read(0,backup,6,1)!=RES_OK||memcmp(vbr,backup,512))return false;
    put(vbr+28,first,4);
    if(disk_write(0,vbr,0,1)!=RES_OK||disk_write(0,vbr,6,1)!=RES_OK||disk_ioctl(0,CTRL_SYNC,nullptr)!=RES_OK)return false;
    block_detach(0);return true;
}
bool make(const SystemFiles& os){
    if(os.efi.empty())return false;
    host::Image img;if(!img.openFile("C.img",DiskSectors*512,true))return false;
    auto disk=guid(),esp=guid(),sys=guid();
    if(disk==esp||disk==sys||esp==sys||!table(img.device,esp,sys,disk))return false;
    BootTarget target{};memcpy(target.magic,OS_BOOT_TARGET_MAGIC,8);memcpy(target.partition,sys.data(),16);
    FATFS fs{};
    if(!begin(img.device,EspFirst,EspCount,fs)||f_mkdir("0:/EFI")!=FR_OK||f_mkdir("0:/EFI/BOOT")!=FR_OK||
       f_mkdir("0:/EFI/OS")!=FR_OK||!storeFile("0:/EFI/BOOT/BOOTX64.EFI",os.efi.data(),UINT(os.efi.size()))||
       !storeFile("0:/EFI/OS/SYSTEM.ID",&target,sizeof target)||!finish(EspFirst))return false;
    fs={};
    if(!begin(img.device,SystemFirst,SystemCount,fs)||!seed("0:/HELLO.TXT",hello)||
       !seed(u8"0:/\u041f\u0440\u0438\u0432\u0456\u0442.txt",u8"\u041f\u0440\u0438\u0432\u0456\u0442, \u0441\u0432\u0456\u0442\u0435!\r\n")||
       !os.populate(false)||!finish(SystemFirst))return false;
    return img.close();
}
bool matchFile(const char* file,const Bytes& expected){
    FIL f{};if(f_open(&f,file,FA_READ)!=FR_OK)return false;
    bool ok=f_size(&f)==expected.size();BYTE data[4096];
    for(size_t offset=0;ok&&offset<expected.size();){
        const auto n=UINT(expected.size()-offset<sizeof data?expected.size()-offset:sizeof data);UINT got=0;
        ok=f_read(&f,data,n,&got)==FR_OK&&got==n&&!memcmp(data,expected.data()+offset,n);offset+=n;
    }
    return f_close(&f)==FR_OK&&ok;
}
bool verify(const fs::path& dir,const fs::path& guest){
    using namespace os::partition;
    host::Image img;if(!img.openFile(dir/"C.img",DiskSectors*512,false,true))return false;
    Table a{},b{};if(scan(img.device,a)!=Result::Ok||a.scheme!=Scheme::Gpt||a.backup||a.count!=2)return false;
    // Read through a fault-injected view to independently verify the backup.
    auto backup=img.device;backup.context=&img.device;
    backup.read=[](void* ctx,Sector l,uint32_t n,uint8_t* data)->int{
        auto* d=static_cast<BlockDevice*>(ctx);return l==1?-1:d->read(d->context,l,n,data);
    };
    if(scan(backup,b)!=Result::Ok||!b.backup||b.count!=a.count)return false;
    for(unsigned i=0;i<a.count;++i)if(a.entries[i].first!=b.entries[i].first||a.entries[i].count!=b.entries[i].count||
        a.entries[i].kind!=b.entries[i].kind||memcmp(a.entries[i].guid,b.entries[i].guid,16))return false;
    const auto& e=a.entries[0];const auto& s=a.entries[1];
    if(e.kind!=Kind::Efi||e.first!=EspFirst||e.count!=EspCount||s.kind!=Kind::Data||s.first!=SystemFirst||s.count!=SystemCount)return false;
    BootTarget target{};memcpy(target.magic,OS_BOOT_TARGET_MAGIC,8);memcpy(target.partition,s.guid,16);
    FATFS vol{};FILINFO info{};
    if(block_bind_partition(0,&img.device,e.first,e.count,1)||f_mount(&vol,"0:",1)!=FR_OK||vol.fs_type!=FS_FAT32||
       !matchFile("0:/EFI/BOOT/BOOTX64.EFI",input(guest/"BOOTX64.EFI"))||
       !matchFile("0:/EFI/OS/SYSTEM.ID",Bytes(reinterpret_cast<BYTE*>(&target),reinterpret_cast<BYTE*>(&target)+sizeof target))||
       f_stat("0:/OS",&info)!=FR_NO_FILE||f_mount(nullptr,"0:",0)!=FR_OK)return false;
    block_detach(0);vol={};
    if(block_bind_partition(0,&img.device,s.first,s.count,1)||f_mount(&vol,"0:",1)!=FR_OK||vol.fs_type!=FS_FAT32||
       f_stat("0:/EFI",&info)!=FR_NO_FILE||!matchFile("0:/OS/KERNEL.BIN",input(guest/"kernel.bin",SystemVolumeBytes)))return false;
    for(const auto& spec:os::module::all)if(!matchFile(installedPath(spec).c_str(),input(guest/spec.name,spec.capacity())))return false;
    if(f_mount(nullptr,"0:",0)!=FR_OK)return false;
    block_detach(0);if(!img.close())return false;
    std::puts("PASS GPT primary/backup, separate FAT32 ESP, loader/target, OS kernel and all modules verified");
    return true;
}
}

int main(int argc, char** argv) try {
    if(argc==4&&!std::strcmp(argv[1],"verify-gpt"))return esp::verify(argv[2],argv[3])?0:1;
    const bool gptTest=argc==4&&!std::strcmp(argv[1],"system-gpt-test");
    const bool gpt=gptTest||(argc==4&&!std::strcmp(argv[1],"system-gpt"));
    const bool photoTest=argc==4 && !std::strcmp(argv[1],"system-photo-test");
    const bool testSettings=gptTest||photoTest || (argc==4 && !std::strcmp(argv[1],"system-test"));
    bool systemDisk=gpt||testSettings || (argc==4 && !std::strcmp(argv[1],"system"));
    bool missing=argc==3 && !std::strcmp(argv[1],"missing");
    bool noManager=argc==3 && !std::strcmp(argv[1],"no-manager");
    bool noEditor=argc==3 && !std::strcmp(argv[1],"no-editor");
    bool noConio=argc==3 && !std::strcmp(argv[1],"no-conio");
    bool noTui=argc==3 && !std::strcmp(argv[1],"no-tui");
    bool noDisplay=argc==3 && !std::strcmp(argv[1],"no-display");
    bool noWm=argc==3 && !std::strcmp(argv[1],"no-wm");
    bool pages=argc==3 && !std::strcmp(argv[1],"pages");
    const char* uiFault=argc==4 && !std::strcmp(argv[1],"uifx-failure")?argv[3]:nullptr;
    const bool failing=argc==4 && !std::strcmp(argv[1],"service-failure");
    const auto* service=failing?os::module::find(std::strcmp(fs::path(argv[3]).filename().string().c_str(),"TASKBAR.APP")==0?os::module::Id::Taskbar:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"DISPLAY.APP")==0?os::module::Id::DisplayServer:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"WINMGR.APP")==0?os::module::Id::WindowManager:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"DIALOG.APP")==0?os::module::Id::Dialog:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"PREVIEW.APP")==0?os::module::Id::Preview:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"EDITOR.APP")==0?os::module::Id::Editor:os::module::Id(0)):nullptr;
    if(failing && !service)return 2;
    const auto source=failing?fs::absolute(argv[3]):fs::path{};
    const bool testDisk=uiFault || failing || missing || pages || noManager || noEditor || noConio || noTui || noDisplay || noWm;
    if ((!systemDisk && !testDisk &&
         (argc!=3 || (std::strcmp(argv[1],"pair") && std::strcmp(argv[1],"pair-wal") && std::strcmp(argv[1],"pair-wal2") && std::strcmp(argv[1],"pair-wal3") && std::strcmp(argv[1],"legacy")))) ||
        !*argv[2] || std::strspn(argv[2], "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")
        != std::strlen(argv[2])) {
        std::fprintf(stderr, "mkimages pair|legacy|missing|pages|no-manager|no-editor|no-conio|no-tui|no-display|no-wm NEW_DIR or system NEW_DIR GUEST_DIR\n");
        return 2;
    }
    SystemFiles os;
    if (systemDisk) {
        const fs::path folder(argv[3]);
        os={input(folder/"diskboot.bin"),input(folder/"kernel.bin",SystemVolumeBytes),input(folder/"version.txt"),{}};
        os.loadModules(folder);
        if(fs::exists(folder/"icons"))for(auto name:iconNames)os.icons.push_back(input(folder/"icons"/name,UIFX_SVG_LIMIT));
        if(fs::exists(folder/"BOOTX64.EFI")){
            os.efi=input(folder/"BOOTX64.EFI");
            if(os.efi.size()<64||le(os.efi.data(),2)!=0x5a4d)throw std::runtime_error("invalid EFI loader");
        }
        os.photo=input(folder/"PHOTO.APP");
        if(!os::module::valid(os::module::external,os.photo.data(),os.photo.size()))throw std::runtime_error("invalid user application");
        os.demo[0]=input(folder/"Lake.bmp",16*1024*1024);
        os.demo[1]=input(folder/"Mountain-lake.png",16*1024*1024);
        os.demo[2]=input(folder/"Wildflowers.jpg",16*1024*1024);
        using namespace os::app::config;
        os.settings=input(folder/"SETTINGS.CFG");os.assoc=input(folder/"assoc.cfg");
        if(std::filesystem::exists(folder/"apps.cfg"))os.apps=input(folder/"apps.cfg",os::user::AppRegistryCapacity-1);
        if(std::filesystem::exists(folder/"drivers.cfg"))os.drivers=input(folder/"drivers.cfg",511);
        for(unsigned i=0;i<PartCount;++i)os.providerConfigs[i]=input(folder/names[i]);
        if(testSettings) {
            // Stable isolated regression fixture, independent of release defaults.
            auto set=[&](Part part,const char* text){os.providerConfigs[part].assign(text,text+strlen(text));};
            set(DisplayPart,"Version=1\nWidth=800\nHeight=600\nFormat=1\n");
            set(MousePart,"Version=1\nMouseSpeed=1\n");
            set(OtherPart,"Version=1\nAccent=0\nStartGraphics=0\n");
        }
        if(os.assoc.empty() || os.assoc.size()>=os::user::AssociationCapacity)throw std::runtime_error("invalid association template length");
        if(os.settings.empty() || os.settings.size()>=os::app::config::Capacity)throw std::runtime_error("invalid settings template length");
        if (!os.valid()) throw std::runtime_error("invalid boot or flat kernel format");
    }
    std::error_code ec;
    if (!fs::create_directory(argv[2], ec)) {
        std::fprintf(stderr, "Refusing to reuse directory: %s\n", argv[2]);
        return 2;
    }
    if (testDisk) {
        if (!fs::is_regular_file(fs::symlink_status(".os-pair")) ||
            fs::file_size(".os-pair")!=sizeof("OS-MODULES-SFD-v1")-1) return 1;
        auto marker=input(".os-pair");
        if (std::memcmp(marker.data(),"OS-MODULES-SFD-v1",marker.size()) ||
            !fs::is_regular_file(fs::symlink_status("C.img")) ||
            fs::file_size("C.img")!=host::sizes[0] ||
            !fs::copy_file("C.img",fs::path(argv[2])/"C.img")) return 1;
        fs::current_path(argv[2]);
        return fixture(missing,noManager,noEditor,noConio,noTui,noDisplay,noWm,service,source,uiFault) ? 0 : 1;
    }
    fs::current_path(argv[2]);
    const unsigned walPair=!std::strcmp(argv[1],"pair-wal3")?3u:!std::strcmp(argv[1],"pair-wal2")?2u:!std::strcmp(argv[1],"pair-wal")?1u:0u;
    if(gpt)return esp::make(os)&&make(host::Disk::exfat,FM_EXFAT,FS_EXFAT,4096,nullptr,testSettings?nullptr:&os,testSettings?0u:3u)?0:1;
    if (!std::strcmp(argv[1], "legacy"))
        return make(host::Disk::fat12, FM_FAT, FS_FAT12, 512) &&
               make(host::Disk::fat16, FM_FAT, FS_FAT16, 1024) ? 0 : 1;
    return make(host::Disk::fat32, FM_FAT32, FS_FAT32, 512, systemDisk?&os:nullptr,nullptr,walPair) &&
           make(host::Disk::exfat, FM_EXFAT, FS_EXFAT, 4096,nullptr,systemDisk && (!testSettings || photoTest)?&os:nullptr,walPair?walPair:(systemDisk&&!testSettings?3u:0u)) ? 0 : 1;
} catch(const std::exception& ex) {
    std::fprintf(stderr,"mkimages: %s\n",ex.what());
    return 1;
}


