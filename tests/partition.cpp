#include "storage/partition.hpp"
#include "ff.h"
#include "diskio.h"
#undef isnan
#undef isinf
#include <array>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <vector>
using namespace os::partition;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"partition:%d %s\n",__LINE__,#x);std::exit(1);}}while(0)
using Bytes=std::array<uint8_t,512>;
void put32(uint8_t* p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=uint8_t(n>>(8*i));}
void put64(uint8_t* p,uint64_t n){put32(p,uint32_t(n));put32(p+4,uint32_t(n>>32));}
void sign(Bytes& b){b[510]=0x55;b[511]=0xaa;}
uint32_t checksum(const uint8_t* p,size_t n){uint32_t c=~0u;while(n--){c^=*p++;for(int i=0;i<8;++i)c=c&1?(c>>1)^0xedb88320u:c>>1;}return ~c;}
void mbrEntry(Bytes& b,unsigned i,uint8_t type,uint32_t start,uint32_t count){
    auto* p=b.data()+446+i*16;p[4]=type;put32(p+8,start);put32(p+12,count);sign(b);
}
struct Mock {
    std::map<Sector,Bytes> data;
    bool offline=false,ro=false;
    BlockDevice d{this,512,100000,
        [](BlockDevice*){return 0;},
        [](void* p)->unsigned{auto& m=*static_cast<Mock*>(p);return (m.offline?BLOCK_OFFLINE:0)|(m.ro?BLOCK_READ_ONLY:0);},
        [](void* p,Sector l,uint32_t n,uint8_t* b){auto& m=*static_cast<Mock*>(p);if(m.offline||l>=m.d.sectors||n>m.d.sectors-l)return -1;
            while(n--){auto i=m.data.find(l++);if(i==m.data.end())memset(b,0,512);else memcpy(b,i->second.data(),512);b+=512;}return 0;},
        [](void* p,Sector l,uint32_t n,const uint8_t* b){auto& m=*static_cast<Mock*>(p);if(m.offline||m.ro||l>=m.d.sectors||n>m.d.sectors-l)return -1;
            while(n--){memcpy(m.data[l++].data(),b,512);b+=512;}return 0;},
        [](void*){return 0;}};
};
constexpr uint8_t BasicData[]={0xa2,0xa0,0xd0,0xeb,0xe5,0xb9,0x33,0x44,0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7};
constexpr uint8_t Esp[]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b};
void gptEntry(Bytes& b,unsigned i,Sector start,Sector count,bool ro=false,bool esp=false){
    auto* p=b.data()+128*i;memcpy(p,esp?Esp:BasicData,16);p[16]=uint8_t(i+1);
    put64(p+32,start);put64(p+40,start+count-1);put64(p+48,ro?Sector(1)<<60:0);
}
void gptHeader(Bytes& b,Sector self,Sector other,Sector array,Sector end,uint32_t crc){
    memcpy(b.data(),"EFI PART",8);put32(b.data()+8,0x10000);put32(b.data()+12,92);
    put64(b.data()+24,self);put64(b.data()+32,other);put64(b.data()+40,34);put64(b.data()+48,end-34);
    b[56]=123;put64(b.data()+72,array);put32(b.data()+80,128);put32(b.data()+84,128);put32(b.data()+88,crc);
    put32(b.data()+16,checksum(b.data(),92));
}
void makeGpt(Mock& m,const Bytes& entries){
    m.data.clear();const Sector end=m.d.sectors-1;
    mbrEntry(m.data[0],0,0xee,1,uint32_t(end>UINT32_MAX?UINT32_MAX:end));
    std::array<uint8_t,16384> all{};memcpy(all.data(),entries.data(),512);
    auto crc=checksum(all.data(),all.size());
    m.data[2]=entries;m.data[end-32]=entries;
    gptHeader(m.data[1],1,end,2,end,crc);gptHeader(m.data[end],end,1,end-32,end,crc);
}
void tests(){
    Mock m;Table t{};
    CHECK(scan(m.d,t)==Result::NoTable);
    mbrEntry(m.data[0],0,0x07,2048,4096);mbrEntry(m.data[0],1,0x0f,8192,16000);
    mbrEntry(m.data[8192],0,0x0b,100,2000);mbrEntry(m.data[8192],1,0x0f,4096,10000);
    mbrEntry(m.data[12288],0,0x06,1,4096);
    CHECK(scan(m.d,t)==Result::Ok&&t.scheme==Scheme::Mbr&&t.count==3&&t.entries[2].first==12289);
    mbrEntry(m.data[12288],1,0x0f,4096,10000);CHECK(scan(m.d,t)==Result::Invalid&&t.count==0);
    m.data.clear();mbrEntry(m.data[0],0,7,2048,4096);mbrEntry(m.data[0],1,7,4096,4096);
    CHECK(scan(m.d,t)==Result::Invalid);
    m.data.clear();mbrEntry(m.data[0],0,7,99999,2);CHECK(scan(m.d,t)==Result::Invalid);
    Bytes entries{};gptEntry(entries,0,2048,4096);gptEntry(entries,1,8192,4096,true);gptEntry(entries,2,16384,4096,false,true);
    makeGpt(m,entries);
    CHECK(scan(m.d,t)==Result::Ok&&t.scheme==Scheme::Gpt&&t.count==3&&!t.backup&&t.entries[1].readOnly&&t.entries[2].kind==Kind::Efi);
    m.data[1][17]^=1;CHECK(scan(m.d,t)==Result::Ok&&t.backup);
    m.data[m.d.sectors-33][0]^=1;CHECK(scan(m.d,t)==Result::Invalid&&t.count==0);
    makeGpt(m,entries);m.data[2][0]^=1;CHECK(scan(m.d,t)==Result::Ok&&t.backup);
    gptEntry(entries,1,4096,4096);makeGpt(m,entries);CHECK(scan(m.d,t)==Result::Invalid);
    m.d.sectors=Sector(1)<<34;entries={};gptEntry(entries,0,(Sector(1)<<32)+2048,4096);
    makeGpt(m,entries);CHECK(scan(m.d,t)==Result::Ok&&t.entries[0].first>UINT32_MAX);
    m.data.clear();m.d.sectors=100000;
    auto& b=m.data[0];memcpy(b.data(),"\xeb\x76\x90""EXFAT   ",11);sign(b);b[108]=9;put64(b.data()+72,100000);
    CHECK(scan(m.d,t)==Result::Ok&&t.scheme==Scheme::Superfloppy&&fatVolume(m.d,t.entries[0]));
    CHECK(block_bind_partition(0,&m.d,100,10,0)==0&&disk_initialize(0)==0);
    Bytes payload{};payload[0]=0x42;CHECK(disk_write(0,payload.data(),9,1)==RES_OK&&m.data[109][0]==0x42);
    CHECK(disk_write(0,payload.data(),10,1)==RES_PARERR&&m.data.count(110)==0);
    CHECK(disk_read(0,payload.data(),9,2)==RES_PARERR);
    CHECK(block_bind_partition(1,&m.d,110,10,1)==0&&(disk_initialize(1)&STA_PROTECT));
    CHECK(disk_write(1,payload.data(),0,1)==RES_WRPRT);
    m.offline=true;CHECK(disk_status(0)&STA_NOINIT);block_detach(0);block_detach(1);
    std::puts("PASS MBR/EBR, GPT CRC and backup, 64-bit LBA, SFD, bounded block slices");
}
// QEMU fixture: two independent exFAT volumes, copied without rewriting
// their contents. MBR uses primary + logical extended; GPT uses two data entries.
void fixture(const char* scheme,const char* source,const char* dest){
    namespace fs=std::filesystem;
    CHECK(!fs::exists(dest));const auto bytes=fs::file_size(source);CHECK(bytes&&bytes%512==0);
    const Sector n=bytes/512,first=2048,second=first+n+2048;
    Mock m;m.d.sectors=second+n+2048;
    CHECK(m.d.sectors<UINT32_MAX);
    if(!strcmp(scheme,"gpt")){
        Bytes e{};gptEntry(e,0,first,n);gptEntry(e,1,second,n);makeGpt(m,e);
    }else{
        CHECK(!strcmp(scheme,"mbr"));mbrEntry(m.data[0],0,7,uint32_t(first),uint32_t(n));
        mbrEntry(m.data[0],1,0x0f,uint32_t(second-1),uint32_t(n+1));mbrEntry(m.data[second-1],0,7,1,uint32_t(n));
    }
    std::ofstream out(dest,std::ios::binary);CHECK(out);out.seekp(std::streamoff(m.d.sectors*512-1));out.put(0);
    for(auto& item:m.data){out.seekp(std::streamoff(item.first*512));out.write(reinterpret_cast<const char*>(item.second.data()),512);}
    std::vector<char> buffer(1024*1024);
    for(Sector start:{first,second}){
        std::ifstream in(source,std::ios::binary);CHECK(in);out.seekp(std::streamoff(start*512));
        while(in){in.read(buffer.data(),buffer.size());out.write(buffer.data(),in.gcount());}
        CHECK(in.eof()&&out);
    }
    out.close();CHECK(out);std::printf("created %s fixture with two partitions\n",scheme);
}
int main(int argc,char** argv){
    if(argc==5&&!strcmp(argv[1],"--image")){fixture(argv[2],argv[3],argv[4]);return 0;}
    CHECK(argc==1);tests();
}
