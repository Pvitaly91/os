#include "core/format_api.hpp"
#include "core/file_search.hpp"
#include "core/format_images.hpp"
#include "core/identity.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

// Exercise the production dispatch and four real ABI entries. Only the
// LibraryOpen syscall is replaced. A host-only fifth handler demonstrates
// registration without changing the preview client.
#include "libs/format_txt.cpp"
#include "libs/format_bmp.cpp"
#include "libs/format_png.cpp"
#include "libs/format_jpeg.cpp"
namespace os::format {
static module::Id missing{},wrongAbi{};
static Status sampleProbe(const Source*,const uint8_t* p,uint32_t n,Info*){
    return n>=6 && !memcmp(p,"DEMO1\n",6)?Status::Ok:Status::Unknown;
}
static Status bindHandler(module::Id id,Handler& h){
    if(id==missing)return Status::Missing;
    int ok=0;
    switch(id){
    case module::Id::FmtTxt:ok=format_txt_main(&h);break;
    case module::Id::FmtBmp:ok=format_bmp_main(&h);break;
    case module::Id::FmtPng:ok=format_png_main(&h);break;
    case module::Id::FmtJpeg:ok=format_jpeg_main(&h);break;
    default:
        if(id!=module::Id(900))return Status::Missing;
        ok=format_txt_main(&h);h.id=900;h.probe=sampleProbe;
        memcpy(h.label,"Demo",5);
        break;
    }
    if(!ok)return Status::Incompatible;
    if(id==wrongAbi)++h.abi;
    return Status::Ok;
}
}
#define OS_FORMAT_HOST
#define OS_FORMAT_TEST_ENTRY {900,module::Id(900),"DEMO1\n",6},
#include "libs/format.cpp"

using namespace os::format;
#define CHECK(expr) do{if(!(expr)){std::fprintf(stderr,"format check %d failed: %s\n",__LINE__,#expr);return 1;}}while(0)
static unsigned liveBlocks=0,calls=0,failOn=0;
static void* allocate(uint32_t n){
    if(++calls==failOn)return nullptr;
    auto* p=std::malloc(n);
    if(p)++liveBlocks;
    return p;
}
static int release(void* p){if(p){--liveBlocks;std::free(p);}return 1;}
static const Heap heap{allocate,release};
struct Input {std::vector<uint8_t> data;uint32_t reads=0,largest=0;Status error=Status::Ok;};
static Status readInput(void* p,uint64_t pos,void* dest,uint32_t n){
    auto& input=*static_cast<Input*>(p);
    ++input.reads;
    if(n>input.largest)input.largest=n;
    if(input.error!=Status::Ok)return input.error;
    if(pos>input.data.size() || n>input.data.size()-pos)return Status::Io;
    memcpy(dest,input.data.data()+size_t(pos),n);
    return Status::Ok;
}
int main(int argc,char** argv){
    CHECK(argc==4);
    CHECK(os::search::extensionMatches("PHOTO.JpEg",os::format::ImageExtensions));
    CHECK(os::search::extensionMatches("Lake.BmP",os::format::ImageExtensions));
    CHECK(!os::search::extensionMatches("picture.jpg.lnk",os::format::ImageExtensions));
    Api old{0,sizeof(Api)},small{Abi,sizeof(Api)-1},api{Abi,sizeof(Api)};
    CHECK(!format_main(&old) && !format_main(&small) && !validApi(old));
    CHECK(format_main(&api) && validApi(api));
    Session s{};
    Info info{};
    std::vector<uint32_t> pixels(MaxWidth*MaxHeight);
    Preview preview{pixels.data(),uint32_t(pixels.size()*4),320,240};
    std::vector<uint32_t> reference;
    for(uint32_t i=0;i<3;++i){
        std::ifstream stream(argv[i+1],std::ios::binary);
        Input in{{std::istreambuf_iterator<char>(stream),{}}};
        const auto n=uint32_t(in.data.size());
        CHECK(n>ProbeBytes);
        Source src{n,&in,readInput,"wrong.TxT",9};
        CHECK(api.open(&src,&s)==Status::Ok);
        CHECK(api.getInfo(&s,&info)==Status::Ok && info.id==Bmp+i && info.kind==Kind::Image);
        CHECK(info.fileBytes==n && info.width==480 && info.height==360);
        CHECK(in.reads==1 && in.largest==ProbeBytes);
        CHECK(api.decodePreview(&s,&heap,&preview)==Status::Ok && !liveBlocks);
        CHECK(preview.width==320 && preview.height==240 && preview.stride==320 &&
              preview.bytes==320*240*4 && preview.peakBytes<=PreviewBudget);
        std::printf("%s input=%u preview=%u peak=%u residual=%u\n",info.label,n,preview.bytes,preview.peakBytes,liveBlocks);
        Preview narrow{pixels.data(),uint32_t(pixels.size()*4),100,200};
        CHECK(api.decodePreview(&s,&heap,&narrow)==Status::Ok && narrow.width==100 && narrow.height==75);
        narrow.capacity=narrow.bytes-1;
        CHECK(api.decodePreview(&s,&heap,&narrow)==Status::Limit && !narrow.bytes && !liveBlocks);
        narrow.maxWidth=0;
        CHECK(api.decodePreview(&s,&heap,&narrow)==Status::Invalid);
        in.error=Status::Io;
        CHECK(api.decodePreview(&s,&heap,&preview)==Status::Io && !liveBlocks && !preview.bytes);
        in.error=Status::Stale;
        CHECK(api.decodePreview(&s,&heap,&preview)==Status::Stale && !liveBlocks && !preview.bytes);
        in.error=Status::Cancelled;
        CHECK(api.decodePreview(&s,&heap,&preview)==Status::Cancelled && !liveBlocks);
        in.error=Status::Ok;
        calls=0;
        CHECK(api.decodePreview(&s,&heap,&preview)==Status::Ok && !liveBlocks);
        const auto count=calls;
        for(failOn=1;failOn<=count;++failOn){
            calls=0;
            CHECK(api.decodePreview(&s,&heap,&preview)==Status::NoMemory && !liveBlocks && !preview.bytes);
        }
        failOn=0;
        api.close(&s);
        CHECK(api.getInfo(&s,&info)==Status::Invalid);
        const auto mem=memory(in.data.data(),n);
        CHECK(api.open(&mem,&s)==Status::Ok);
        Image image{};
        CHECK(api.decodeImage(&s,&heap,&image)==Status::Ok && liveBlocks==1);
        api.close(&s);
        CHECK(image.width==480 && image.height==360 && image.stride==480 && image.capacity==480*360);
        if(!i)reference.assign(image.pixels,image.pixels+image.capacity);
        if(i==1)CHECK(!memcmp(reference.data(),image.pixels,image.capacity*4));
        unsigned different=0;
        for(uint32_t j=1;j<image.capacity;++j)if(image.pixels[j]!=image.pixels[j-1])++different;
        CHECK(different>5000);
        discard(heap,image);
        CHECK(!liveBlocks);
        for(const auto length:{1u,16u,n/2,n-2}){
            const auto shortInput=memory(in.data.data(),length,"file.jpg");
            if(api.open(&shortInput,&s)==Status::Ok){
                CHECK(api.decodeImage(&s,&heap,&image)!=Status::Ok && !liveBlocks && !image.pixels);
                api.close(&s);
            }
        }
        src.bytes=(uint64_t(1)<<32)+n;
        CHECK(api.probe(&src,&info)==Status::Limit && info.fileBytes==src.bytes);
        if(!i){
            missing=os::module::Id::FmtBmp;
            CHECK(api.probe(&mem,&info)==Status::Missing);
            missing={};wrongAbi=os::module::Id::FmtBmp;
            CHECK(api.probe(&mem,&info)==Status::Incompatible);
            wrongAbi={};
            auto copy=in.data;
            // No read or allocation beyond the probe if the full decode
            // cannot fit the preview budget, even with an otherwise valid BMP.
            Input big{in.data};
            big.data[18]=big.data[22]=0;
            big.data[19]=big.data[23]=4;
            const Source overBudget{54+1024*1024*3,&big,readInput,"big.BmP",7};
            CHECK(api.open(&overBudget,&s)==Status::Ok);
            calls=0;
            CHECK(api.decodePreview(&s,&heap,&preview)==Status::Limit && !calls && big.reads==1);
            api.close(&s);
            big.data[28]=8;
            CHECK(api.probe(&overBudget,&info)==Status::Unsupported);
            copy[18]=copy[19]=0;
            auto bad=memory(copy.data(),n);
            CHECK(api.probe(&bad,&info)==Status::Corrupt);
            copy[21]=0x7f;
            CHECK(api.probe(&bad,&info)==Status::Limit);
        }else if(i==1){
            auto pngVariant=in.data;
            pngVariant[28]=1;
            uint32_t crc=os::photo::crc(pngVariant.data()+12,17);
            for(int k=0;k<4;++k)pngVariant[29+k]=uint8_t(crc>>(24-k*8));
            const auto interlaced=memory(pngVariant.data(),n,"indexed.PnG");
            CHECK(api.probe(&interlaced,&info)==Status::Unsupported && info.id==Png);
            in.data[29]^=1;
            CHECK(api.probe(&mem,&info)==Status::Corrupt);
        }else{
            auto progressive=in.data;
            uint32_t pos=2;
            while(pos+1<n && (progressive[pos]!=255 || progressive[pos+1]!=0xc0))++pos;
            CHECK(pos+1<ProbeBytes);
            progressive[pos+1]=0xc2;
            const auto variant=memory(progressive.data(),n,"image.JpEg");
            CHECK(api.probe(&variant,&info)==Status::Unsupported && info.id==Jpeg &&
                  info.width==480 && info.height==360);
            std::vector<uint8_t> tagged={255,216,255,225,0x10,2};
            tagged.resize(tagged.size()+4096,0);
            tagged.insert(tagged.end(),in.data.begin()+2,in.data.end());
            const auto lateSof=memory(tagged.data(),uint32_t(tagged.size()),"IMAGE.JPG");
            CHECK(api.open(&lateSof,&s)==Status::Ok && s.info.id==Jpeg && !s.info.width);
            CHECK(api.decodePreview(&s,&heap,&preview)==Status::Limit && !liveBlocks);
            CHECK(api.decodeImage(&s,&heap,&image)==Status::Ok && image.width==480 && image.height==360);
            discard(heap,image);
            api.close(&s);
        }
    }
    const char textData[]=u8"\ufeffПривіт, світе!\r\n";
    auto src=memory(textData,sizeof(textData)-1,"note.TXT");
    CHECK(api.open(&src,&s)==Status::Ok && s.info.id==Utf8 && api.validateText(&src)==Status::Ok);
    char buffer[64]{};
    Text sample{buffer,3};
    CHECK(api.readText(&s,&sample)==Status::Ok && sample.bytes==2 && sample.truncated);
    CHECK(!memcmp(buffer,u8"П",2));
    CHECK(api.decodePreview(&s,nullptr,&preview)==Status::Ok && preview.bytes==sizeof(textData)-4 &&
          !preview.truncated && !memcmp(preview.data,textData+3,preview.bytes));
    api.close(&s);
    src=memory(nullptr,0,"empty.TxT");
    CHECK(api.open(&src,&s)==Status::Ok && api.readText(&s,&sample)==Status::Ok && !sample.bytes && !sample.truncated);
    api.close(&s);
    src=memory("a",1,"README");
    CHECK(api.probe(&src,&info)==Status::Ok && info.kind==Kind::Text);
    for(const char* path:{"a.TeXT","asm.S","b.PY","C:\\test\\ChAnGeLoG"}){
        src=memory(nullptr,0,path);
        CHECK(api.probe(&src,&info)==Status::Ok && info.id==Utf8);
    }
    src=memory("a",1,"data.xxx");
    CHECK(api.probe(&src,&info)==Status::Unknown);
    src=memory("a\0b",3,"bad.txt");
    CHECK(api.probe(&src,&info)==Status::Unknown && api.validateText(&src)==Status::Corrupt);
    src=memory("\xe2\x82",2,"bad.txt");
    CHECK(api.probe(&src,&info)==Status::Corrupt && api.validateText(&src)==Status::Corrupt);
    for(const char* bad:{"\xc0\x80","\xed\xa0\x80","\xf4\x90\x80\x80","\xe0\x80\x80","\xf0\x80\x80\x80"}){
        src=memory(bad,uint32_t(strlen(bad)));
        CHECK(api.validateText(&src)==Status::Corrupt);
    }
    std::vector<uint8_t> longText(MaxText+2,'x');
    longText[ProbeBytes-1]=0xc3;longText[ProbeBytes]=0xa9;
    longText[MaxText-1]=0xe2;longText[MaxText]=0x82;longText[MaxText+1]=0xac;
    src=memory(longText.data(),uint32_t(longText.size()),"large.txt");
    CHECK(api.open(&src,&s)==Status::Ok && api.validateText(&src)==Status::Ok);
    CHECK(api.decodePreview(&s,nullptr,&preview)==Status::Ok && preview.bytes==MaxText-1 && preview.truncated);
    api.close(&s);
    longText.back()=0;
    CHECK(api.validateText(&src)==Status::Corrupt);
    src=memory("DEMO1\nsample",12,"sample.extra");
    CHECK(api.open(&src,&s)==Status::Ok && s.info.id==900 && api.decodePreview(&s,nullptr,&preview)==Status::Ok);
    CHECK(preview.bytes==12 && !memcmp(preview.data,"DEMO1\nsample",12));
    api.close(&s);
    CHECK(!liveBlocks);
    std::puts("PASS format API, image identity, UTF-8, preview, budgets, failure cleanup and registered sample");
}
