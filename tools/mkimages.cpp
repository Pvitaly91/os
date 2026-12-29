#include "host/image.hpp"
#include "x86/modules.hpp"
#include "core/provider_config.hpp"
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>
#include <stdexcept>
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
    default:throw std::runtime_error("invalid module folder");
    }
    char name[13];os::module::diskFilename(spec.id,name);
    return path+"/"+name;
}
struct SystemFiles {
    Bytes boot, kernel, version;
    std::vector<Bytes> modules;
    Bytes settings,assoc,apps;
    Bytes providerConfigs[os::app::config::PartCount];
    Bytes photo, demo[3];
    bool populateDemo() const {
        const char* paths[]={"0:/Photos/Lake.bmp","0:/Photos/Mountain-lake.png","0:/Photos/Wildflowers.jpg"};
        if(f_mkdir("0:/Apps")!=FR_OK || f_mkdir("0:/Photos")!=FR_OK ||
           !storeFile("0:/Apps/Photo.app",photo.data(),UINT(photo.size())))return false;
        for(unsigned i=0;i<3;++i)if(!storeFile(paths[i],demo[i].data(),UINT(demo[i].size())))return false;
        return true;
    }
    void loadModules(const fs::path& folder) {
        for (const auto& spec : os::module::all) {
            auto data=input(folder/spec.name);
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
            le(kernel.data()+8)<0x11000 || le(kernel.data()+8)>=0x10000+kernel.size()) return false;
        unsigned sum=0;
        for(size_t i=0;i<kernel.size();i+=4) sum+=le(kernel.data()+i);
        return sum==0;
    }
    bool populate() const {
        constexpr BYTE flags=AM_SYS|AM_HID|AM_RDO;
        if (!(f_mkdir("0:/OS")==FR_OK &&
            storeFile("0:/OS/kernel.bin",kernel.data(),(UINT)kernel.size()) &&
            storeFile("0:/OS/version.txt",version.data(),(UINT)version.size()) &&
            f_chmod("0:/OS/KERNEL.BIN",flags,flags)==FR_OK &&
            f_chmod("0:/OS/VERSION.TXT",AM_SYS|AM_RDO,flags)==FR_OK &&
            f_chmod("0:/OS",AM_SYS|AM_HID,flags)==FR_OK)) return false;
        for (auto dir : {"0:/OS/Drivers","0:/OS/Apps","0:/OS/System","0:/OS/Tools","0:/OS/Libs","0:/OS/Configs"}) {
            if (f_mkdir(dir)!=FR_OK || f_chmod(dir,AM_SYS,flags)!=FR_OK) return false;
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
        return (apps.empty()||storeFile("0:/OS/Configs/apps.cfg",apps.data(),(UINT)apps.size())) && storeFile("0:/OS/Configs/assoc.cfg",assoc.data(),(UINT)assoc.size()) && storeFile("0:/OS/Configs/settings.cfg",settings.data(),(UINT)settings.size()) &&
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
    const auto bytes=input(source);
    if(!os::module::valid(spec,bytes.data(),bytes.size()))return false;
    const auto path=installedPath(spec);
    if(f_chmod(path.c_str(),0,AM_RDO)!=FR_OK || f_unlink(path.c_str())!=FR_OK ||
        !storeFile(path.c_str(),bytes.data(),(UINT)bytes.size()) ||
        f_chmod(path.c_str(),AM_SYS|AM_RDO,AM_SYS|AM_HID|AM_RDO)!=FR_OK)return false;
    return true;
}

// Test-only changes occur on a new, exclusive copy of the test seed.
static bool fixture(bool missing,bool noManager,bool noEditor,bool noConio,bool noTui,bool noDisplay,bool noWm,const os::module::Spec* service,const fs::path& source) {
    host::Image img;
    FATFS volume{};
    if (!img.open(host::Disk::fat32,false) || block_bind(0,&img.device) ||
        f_mount(&volume,"0:",1)!=FR_OK || volume.fs_type!=FS_FAT32 || volume.volbase!=0) return false;
    FILINFO info{};
    if (f_stat("0:/OS/KERNEL.BIN",&info)!=FR_OK || !(info.fattrib & AM_SYS)) return false;
    if (service) {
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
static bool make(host::Disk disk, BYTE fmt, BYTE expected, DWORD cluster, const SystemFiles* os=nullptr,const SystemFiles* demos=nullptr) {
    host::Image img;
    if (!img.open(disk, true) || block_bind(0, &img.device)) return false;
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
    return img.close();
}

int main(int argc, char** argv) try {
    const bool photoTest=argc==4 && !std::strcmp(argv[1],"system-photo-test");
    const bool testSettings=photoTest || (argc==4 && !std::strcmp(argv[1],"system-test"));
    bool systemDisk=testSettings || (argc==4 && !std::strcmp(argv[1],"system"));
    bool missing=argc==3 && !std::strcmp(argv[1],"missing");
    bool noManager=argc==3 && !std::strcmp(argv[1],"no-manager");
    bool noEditor=argc==3 && !std::strcmp(argv[1],"no-editor");
    bool noConio=argc==3 && !std::strcmp(argv[1],"no-conio");
    bool noTui=argc==3 && !std::strcmp(argv[1],"no-tui");
    bool noDisplay=argc==3 && !std::strcmp(argv[1],"no-display");
    bool noWm=argc==3 && !std::strcmp(argv[1],"no-wm");
    bool pages=argc==3 && !std::strcmp(argv[1],"pages");
    const bool failing=argc==4 && !std::strcmp(argv[1],"service-failure");
    const auto* service=failing?os::module::find(std::strcmp(fs::path(argv[3]).filename().string().c_str(),"TASKBAR.APP")==0?os::module::Id::Taskbar:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"DISPLAY.APP")==0?os::module::Id::DisplayServer:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"WINMGR.APP")==0?os::module::Id::WindowManager:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"DIALOG.APP")==0?os::module::Id::Dialog:
        std::strcmp(fs::path(argv[3]).filename().string().c_str(),"EDITOR.APP")==0?os::module::Id::Editor:os::module::Id(0)):nullptr;
    if(failing && !service)return 2;
    const auto source=failing?fs::absolute(argv[3]):fs::path{};
    const bool testDisk=failing || missing || pages || noManager || noEditor || noConio || noTui || noDisplay || noWm;
    if ((!systemDisk && !testDisk &&
         (argc!=3 || (std::strcmp(argv[1],"pair") && std::strcmp(argv[1],"legacy")))) ||
        !*argv[2] || std::strspn(argv[2], "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")
        != std::strlen(argv[2])) {
        std::fprintf(stderr, "mkimages pair|legacy|missing|pages|no-manager|no-editor|no-conio|no-tui|no-display|no-wm NEW_DIR or system NEW_DIR GUEST_DIR\n");
        return 2;
    }
    SystemFiles os;
    if (systemDisk) {
        const fs::path folder(argv[3]);
        os={input(folder/"diskboot.bin"),input(folder/"kernel.bin"),input(folder/"version.txt"),{}};
        os.loadModules(folder);
        os.photo=input(folder/"PHOTO.APP");
        if(!os::module::valid(os::module::external,os.photo.data(),os.photo.size()))throw std::runtime_error("invalid user application");
        os.demo[0]=input(folder/"Lake.bmp",16*1024*1024);
        os.demo[1]=input(folder/"Mountain-lake.png",16*1024*1024);
        os.demo[2]=input(folder/"Wildflowers.jpg",16*1024*1024);
        using namespace os::app::config;
        os.settings=input(folder/"SETTINGS.CFG");os.assoc=input(folder/"assoc.cfg");
        if(std::filesystem::exists(folder/"apps.cfg"))os.apps=input(folder/"apps.cfg",os::user::AppRegistryCapacity-1);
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
        return fixture(missing,noManager,noEditor,noConio,noTui,noDisplay,noWm,service,source) ? 0 : 1;
    }
    fs::current_path(argv[2]);
    if (!std::strcmp(argv[1], "legacy"))
        return make(host::Disk::fat12, FM_FAT, FS_FAT12, 512) &&
               make(host::Disk::fat16, FM_FAT, FS_FAT16, 1024) ? 0 : 1;
    return make(host::Disk::fat32, FM_FAT32, FS_FAT32, 512, systemDisk?&os:nullptr) &&
           make(host::Disk::exfat, FM_EXFAT, FS_EXFAT, 4096,nullptr,systemDisk && (!testSettings || photoTest)?&os:nullptr) ? 0 : 1;
} catch(const std::exception& ex) {
    std::fprintf(stderr,"mkimages: %s\n",ex.what());
    return 1;
}


