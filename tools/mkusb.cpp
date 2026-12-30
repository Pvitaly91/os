#include "host/image.hpp"
#include "ff.h"
#include "diskio.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstring>

namespace fs=std::filesystem;
struct Entry {fs::path local;std::string path;uint64_t bytes;bool directory;};
static void require(bool b,const char* message){if(!b)throw std::runtime_error(message);}
static int make(const fs::path& source,const fs::path& output){
    require(fs::is_directory(fs::symlink_status(source)),"expected source directory");
    std::vector<Entry> entries;
    uint64_t total=0;
    for(const auto& e:fs::recursive_directory_iterator(source)){
        const auto s=e.symlink_status();
        require(fs::is_directory(s)||fs::is_regular_file(s),"non-regular source entry");
        const auto path="0:/"+e.path().lexically_relative(source).generic_u8string();
        bool dir=fs::is_directory(s);auto size=dir?0:e.file_size();
        require(size<=UINT64_MAX-total-8192,"size overflow");total+=((size+4095)/4096)*4096+8192;
        entries.push_back({e.path(),path,size,dir});
    }
    // Leave space for exFAT metadata and directory entries. A small source
    // is a small flash drive; no fixed image capacity or per-file RAM buffer.
    require(total<UINT64_MAX-32*host::MiB-total/16,"capacity overflow");
    const auto bytes=((total+total/16+32*host::MiB+host::MiB-1)/host::MiB)*host::MiB;
    require(bytes<=uint64_t(0xffffffffu)*512,"image exceeds the OS block address range");
    auto space=fs::space(output.parent_path());require(space.available>=bytes,"insufficient free space");
    host::Image image;
    require(image.openFile(output,bytes,true),"cannot create new USB image (will not overwrite)");
    require(block_bind(0,&image.device)==0,"block bind failed");
    FATFS volume{};MKFS_PARM options{FM_SFD|FM_EXFAT,1,1,512,4096};
    BYTE work[8192];require(f_mkfs("0:",&options,work,sizeof work)==FR_OK,"exFAT format failed");
    require(f_mount(&volume,"0:",1)==FR_OK&&volume.fs_type==FS_EXFAT,"exFAT mount failed");
    std::vector<char> chunk(64*1024),check(chunk.size());
    size_t files=0;uint64_t copied=0;
    for(const auto& e:entries){
        if(e.directory){require(f_mkdir(e.path.c_str())==FR_OK,"cannot create directory");continue;}
        std::ifstream in(e.local,std::ios::binary);require(bool(in),"cannot read input");
        FIL f{};require(f_open(&f,e.path.c_str(),FA_CREATE_NEW|FA_WRITE)==FR_OK,"cannot create destination file");
        uint64_t left=e.bytes;
        while(left){auto n=UINT(left<chunk.size()?left:chunk.size());UINT written=0;
            require(bool(in.read(chunk.data(),n)),"short source read");
            require(f_write(&f,chunk.data(),n,&written)==FR_OK&&written==n,"short USB write");left-=n;
        }
        require(f_close(&f)==FR_OK,"USB file close failed");
        require(in.peek()==std::char_traits<char>::eof(),"source changed during copy");
        ++files;copied+=e.bytes;
    }
    require(disk_ioctl(0,CTRL_SYNC,nullptr)==RES_OK&&f_mount(nullptr,"0:",0)==FR_OK,"image sync failed");
    require(f_mount(&volume,"0:",1)==FR_OK,"readback mount failed");
    for(const auto& e:entries){
        if(e.directory){FILINFO i{};require(f_stat(e.path.c_str(),&i)==FR_OK&&(i.fattrib&AM_DIR),"directory readback failed");continue;}
        std::ifstream in(e.local,std::ios::binary);FIL f{};
        require(bool(in)&&f_open(&f,e.path.c_str(),FA_READ)==FR_OK&&f_size(&f)==e.bytes,"readback open/size failed");
        uint64_t left=e.bytes;
        while(left){auto n=UINT(left<chunk.size()?left:chunk.size());UINT got=0;
            require(bool(in.read(chunk.data(),n))&&f_read(&f,check.data(),n,&got)==FR_OK&&got==n&&
                !std::memcmp(chunk.data(),check.data(),n),"USB byte verification failed");left-=n;
        }
        require(f_close(&f)==FR_OK,"readback close failed");
    }
    require(f_mount(nullptr,"0:",0)==FR_OK,"unmount failed");block_detach(0);require(image.close(),"image close failed");
    std::printf("PASS USB exFAT: %zu files, %llu bytes verified, %llu MiB capacity\n",files,(unsigned long long)copied,(unsigned long long)(bytes/host::MiB));
    return 0;
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    if(argc!=3){std::fprintf(stderr,"mkusb SOURCE_DIRECTORY NEW_IMAGE\n");return 2;}
    return make(fs::absolute(argv[1]),fs::absolute(argv[2]));
}catch(const std::exception& e){std::fprintf(stderr,"mkusb: %s\n",e.what());return 1;}
