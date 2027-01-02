#pragma once
#include <stdint.h>
#include <string.h>

// Process-local tables only. Never put a Source, Heap, Session or Api in IPC.
// A caller owns each buffer, the source context and name until close(). The
// callback copies the whole requested range or returns an error (including
// short reads); it must not hold an FS lock across calls into a decoder.
namespace os::format {
constexpr uint32_t Abi=1, ProbeBytes=4096, MaxText=32768;
constexpr uint32_t MaxWidth=320, MaxHeight=240, MaxFile=16u*1024*1024;
constexpr uint32_t PreviewBudget=4u*1024*1024;
enum class Status:uint32_t {Ok,Unknown,Unsupported,Corrupt,Limit,NoMemory,Stale,Cancelled,Io,Missing,Incompatible,Invalid};
enum class Kind:uint32_t {None,Text,Image};
enum : uint32_t {Utf8=1,Bmp=2,Png=3,Jpeg=4,Svg=5};
enum : uint32_t {Metadata=1,ReadText=2,DecodePreview=4,DecodeImage=8,DecodeAtSize=16};
struct Source {
    uint64_t bytes;
    void* context;
    Status (*read)(void*,uint64_t,void*,uint32_t);
    const char* name;
    uint32_t nameBytes;
};
inline Status memoryRead(void* p,uint64_t off,void* dest,uint32_t n){
    if(!p || !dest || off>0xffffffffu-n)return Status::Invalid;
    memcpy(dest,static_cast<const uint8_t*>(p)+uint32_t(off),n);
    return Status::Ok;
}
inline Source memory(const void* p,uint32_t bytes,const char* name=nullptr){
    uint32_t n=0;
    if(name)while(n<4096 && name[n])++n;
    return {bytes,const_cast<void*>(p),p||!bytes?memoryRead:nullptr,name,n};
}
inline Status readRange(const Source& src,uint64_t off,void* dest,uint32_t n){
    if(!src.read || off>src.bytes || n>src.bytes-off || (n&&!dest))return Status::Invalid;
    return n?src.read(src.context,off,dest,n):Status::Ok;
}
struct Info {
    uint32_t abi,size,id;
    Kind kind;
    uint32_t capabilities,width,height;  // original dimensions
    char label[16];
    alignas(8) uint64_t fileBytes;
};
static_assert(sizeof(Info)==56,"shared format metadata layout");
struct Heap {void* (*allocate)(uint32_t);int (*release)(void*);};
// Full decode transfers ownership of pixels to the caller until discard().
// XRGB8888, stride and capacity in pixels. Input pixels must be null.
// With DecodeAtSize, nonzero width AND height request a vector raster size;
// zero width and height request native dimensions. Other handlers ignore dimensions.
struct Image {uint32_t width,height;uint32_t* pixels;uint32_t stride,capacity;};
inline void discard(const Heap& heap,Image& image){
    if(image.pixels)heap.release(image.pixels);
    image={};
}
// First four fields are inputs. Capacity and bytes are in bytes; stride is
// in pixels. Text is UTF-8 without a terminator or leading signature (BOM).
struct Preview {
    void* data;
    uint32_t capacity,maxWidth,maxHeight;
    uint32_t bytes,width,height,stride,truncated,peakBytes;
};
struct Text {char* data;uint32_t capacity,bytes,truncated;};
struct Session;
struct Handler {
    uint32_t abi,size,id;
    Kind kind;
    uint32_t capabilities;
    char label[16],extensions[96];
    Status (*probe)(const Source*,const uint8_t*,uint32_t,Info*);
    Status (*readText)(const Source*,Text*);
    Status (*validateText)(const Source*);
    Status (*decodePreview)(const Session*,const Heap*,Preview*);
    Status (*decodeImage)(const Session*,const Heap*,Image*);
};
using HandlerStart=int(*)(Handler*);
struct Session {
    Source source;
    Info info;
    Handler handler;
};
struct Api {
    uint32_t abi,size;
    Status (*probe)(const Source*,Info*);
    Status (*open)(const Source*,Session*);
    Status (*getInfo)(const Session*,Info*);
    void (*close)(Session*);
    Status (*readText)(const Session*,Text*);
    Status (*decodePreview)(const Session*,const Heap*,Preview*);
    Status (*decodeImage)(const Session*,const Heap*,Image*);
    // Explicit text validation is independent of extension and magic.
    // Validate the entire input (including data beyond the preview limit).
    Status (*validateText)(const Source*);
};
using Start=int(*)(Api*);
inline bool validApi(const Api& a){
    return a.abi==Abi && a.size==sizeof(Api) && a.probe && a.open && a.getInfo && a.close &&
           a.readText && a.decodePreview && a.decodeImage && a.validateText;
}
}
