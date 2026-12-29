#pragma once
#include "core/clipboard_protocol.hpp"
#include "fs/files.hpp"
#include <string.h>

namespace os::clipboard {
inline bool validText(const uint8_t* p,uint32_t n) {
    for(uint32_t i=0;i<n;) {
        uint32_t c=p[i++];
        if(!c)return false;
        if(c<0x80)continue;
        if(c<0xc2 || c>0xf4)return false;
        unsigned more=c<0xe0?1:c<0xf0?2:3;
        uint32_t cp=c&(0x3f>>more);
        if(more>n-i)return false;
        for(unsigned j=0;j<more;++j) {
            c=p[i++];
            if((c&0xc0)!=0x80)return false;
            cp=(cp<<6)|(c&63);
        }
        if((more==2 && cp<0x800) || (more==3 && cp<0x10000) ||
          (cp>=0xd800 && cp<=0xdfff) || cp>0x10ffff)return false;
    }
    return true;
}
// Canonical absolute paths, each NUL-terminated; no drive roots or traversal.
inline bool validPaths(const uint8_t* p,uint32_t n,uint32_t count) {
    uint32_t pos=0;
    for(uint32_t i=0;i<count;++i) {
        uint32_t start=pos;
        while(pos<n && p[pos])++pos;
        if(pos==n || pos-start<4 || pos-start>=PathCapacity)return false;
        const auto* s=reinterpret_cast<const char*>(p+start);
        Path path;
        if(Path::parse(s,path)!=Error::ok || path.root() || strcmp(s,path.text()))return false;
        ++pos;
    }
    return pos==n;
}
// The service is a transport, not an image or rich-text decoder. Validate
// textual encodings and image signatures; consumers validate full contents.
inline bool validPayload(uint32_t format,const uint8_t* p,uint32_t n,uint32_t items){
    if(!p||!n)return false;
    switch(format){
    case Utf8:case Html:case Rtf:return validText(p,n);
    case Paths:return validPaths(p,n,items);
    case Png:{const uint8_t sig[]={137,80,78,71,13,10,26,10};return n>=8&&!memcmp(p,sig,8);}
    case Jpeg:return n>=3&&p[0]==0xff&&p[1]==0xd8&&p[2]==0xff;
    case Bmp:return n>=14&&p[0]=='B'&&p[1]=='M';
    case Binary:return true;
    default:return false;
    }
}
class Store {
    using Allocate=void*(*)(uint32_t);
    using Release=int(*)(void*);
    Allocate alloc;
    Release free;
    Info state{1,None,0,0,0};
    uint8_t* data=nullptr;
    struct Saved {Info info;uint8_t* data;};
    Saved history[HistoryLimit]{};
    unsigned count=0,total=0;
    bool matches(uint32_t generation) const {return !generation || generation==state.generation;}
    Saved take(unsigned at){Saved item=history[at];total-=item.info.bytes;
        for(unsigned j=at+1;j<count;++j)history[j-1]=history[j];history[--count]={};return item;}
    void discard(unsigned at){free(take(at).data);}
    void archive(){
        if(!data)return;
        // Never turn an old move into an active move. Large copies remain
        // usable as current data but do not consume the history RAM budget.
        if(state.intent!=Copy||state.bytes>HistoryBytes){free(data);data=nullptr;return;}
        // Identical snapshots need not occupy several history slots.
        for(unsigned i=0;i<count;++i)if(history[i].info.format==state.format&&history[i].info.bytes==state.bytes&&history[i].info.items==state.items&&!memcmp(history[i].data,data,state.bytes)){discard(i);break;}
        while(count==HistoryLimit||total>HistoryBytes-state.bytes)discard(count-1);
        for(unsigned i=count;i>0;--i)history[i]=history[i-1];++count;total+=state.bytes;history[0]={state,data};data=nullptr;
    }
public:
    Store(Allocate a,Release r):alloc(a),free(r){}
    Store(const Store&)=delete;
    Store& operator=(const Store&)=delete;
    ~Store(){if(data)free(data);while(count)discard(count-1);}
    const Info& info() const {return state;}
    uint32_t set(const Request& r,const void* source) {
        if(!validRequest(r) || r.operation!=Set || !source)return user::BadArgument;
        if(!matches(r.expected))return Stale;
        if(state.generation==0xffffffffu)return user::Unavailable;
        auto* next=static_cast<uint8_t*>(alloc(r.bytes));
        if(!next)return user::OutOfMemory;
        memcpy(next,source,r.bytes);
        const bool valid=validPayload(r.format,next,r.bytes,r.items);
        if(!valid){free(next);return user::BadArgument;}
        // Publish the complete validated private snapshot only after allocation.
        archive();
        data=next;
        state={state.generation+1,r.format,r.intent,r.bytes,r.items};
        return user::Ok;
    }
    void list(HistoryCatalog& out)const{
        out={};out.count=count;
        for(unsigned i=0;i<count;++i){const auto& h=history[i];auto& row=out.rows[i];row.info=h.info;
            if(h.info.format!=Utf8&&h.info.format!=Paths&&h.info.format!=Html&&h.info.format!=Rtf)continue;
            // Copy a complete UTF-8 prefix; don't allow control bytes to
            // create extra menu rows or terminal escape sequences.
            unsigned pos=0;while(pos<h.info.bytes&&pos+1<sizeof row.preview&&h.data[pos]){
                const auto c=h.data[pos];unsigned len=c<128?1:c<224?2:c<240?3:4;
                if(pos+len>=sizeof row.preview||pos+len>h.info.bytes)break;
                if(len==1)row.preview[pos]=c<32||c==127?' ':char(c);else memcpy(row.preview+pos,h.data+pos,len);pos+=len;
            }
            // FAT path validation doesn't promise text rendering safety.
            if(pos&&!validText(reinterpret_cast<const uint8_t*>(row.preview),pos))row.preview[0]=0;
        }
    }
    uint32_t restore(uint32_t expected,uint32_t id){
        if(!expected||!id)return user::BadArgument;if(!matches(expected))return Stale;
        if(state.generation==0xffffffffu)return user::Unavailable;
        unsigned i=0;while(i<count&&history[i].info.generation!=id)++i;if(i==count)return Stale;
        auto selected=take(i);const auto generation=state.generation+1;archive();data=selected.data;state=selected.info;state.generation=generation;return user::Ok;
    }
    uint32_t clearHistory(uint32_t expected){if(!expected)return user::BadArgument;if(!matches(expected))return Stale;while(count)discard(count-1);return user::Ok;}
    uint32_t get(uint32_t expected,void* destination,uint32_t capacity) const {
        if(!expected || !destination)return user::BadArgument;
        if(!matches(expected))return Stale;
        if(!data)return user::Empty;
        if(capacity<state.bytes)return user::BadArgument;
        memcpy(destination,data,state.bytes);
        return user::Ok;
    }
    uint32_t clear(uint32_t expected) {
        if(!matches(expected))return Stale;
        if(!data)return user::Ok;
        if(state.generation==0xffffffffu)return user::Unavailable;
        free(data);data=nullptr;
        state={state.generation+1,None,0,0,0};
        return user::Ok;
    }
};
}
