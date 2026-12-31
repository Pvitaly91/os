#include "core/format_api.hpp"

namespace os::format::text {
constexpr char extensions[]="txt;md;log;ini;cfg;conf;csv;tsv;xml;html;htm;json;yaml;yml;c;h;cpp;hpp;asm;css;js;text;s;py";
bool matches(const char* p,uint32_t length,const char* choices){
    while(*choices){
        uint32_t i=0;
        bool equal=true;
        while(*choices && *choices!=';'){
            const char c=i<length?p[i]:0;
            if((c>='A' && c<='Z'?char(c+32):c)!=*choices)equal=false;
            ++i;++choices;
        }
        if(equal && i==length)return true;
        if(*choices)++choices;
    }
    return false;
}
bool textHint(const Source& src){
    uint32_t base=0,ext=0;
    for(uint32_t i=0;i<src.nameBytes;++i){
        if(src.name[i]=='\\'||src.name[i]=='/'){base=i+1;ext=0;}
        else if(src.name[i]=='.')ext=i+1;
    }
    if(!src.name || base==src.nameBytes)return false;
    return ext?matches(src.name+ext,src.nameBytes-ext,extensions):
        matches(src.name+base,src.nameBytes-base,"readme;license;copying;authors;makefile;changelog;news;todo");
}
bool bom(const uint8_t* bytes,uint32_t n){
    return n>=3 && bytes[0]==0xef && bytes[1]==0xbb && bytes[2]==0xbf;
}
// Stateful so a chunk boundary never grants an exception to UTF-8 rules.
// Match the editor policy on ASCII controls. Overlong encodings, surrogates
// and code points above U+10FFFF are rejected on their first invalid byte.
struct Validator {
    uint32_t remaining=0,low=0x80,high=0xbf,partial=0;
    bool feed(const uint8_t* bytes,uint32_t length){
        for(uint32_t i=0;i<length;++i){
            const uint32_t c=bytes[i];
            if(remaining){
                if(c<low || c>high)return false;
                low=0x80;high=0xbf;
                if(!--remaining)partial=0;
                else ++partial;
            }else if(c<128){
                if(c==127 || (c<32 && c!=9 && c!=10 && c!=13))return false;
            }else{
                if(c<0xc2 || c>0xf4)return false;
                remaining=c<0xe0?1:c<0xf0?2:3;
                partial=1;
                if(c==0xe0)low=0xa0;
                if(c==0xed)high=0x9f;
                if(c==0xf0)low=0x90;
                if(c==0xf4)high=0x8f;
            }
        }
        return true;
    }
};
Status identify(const Source* src,const uint8_t* data,uint32_t n,Info*){
    Validator v{};
    if(!v.feed(data,n))return Status::Unknown;
    const bool hint=textHint(*src);
    if(v.remaining && src->bytes==n)return hint?Status::Corrupt:Status::Unknown;
    if(n<4 && !hint && !bom(data,n))return Status::Unknown;
    return Status::Ok;
}
Status validate(const Source* src){
    Validator v{};
    uint8_t chunk[2048];
    uint64_t off=0;
    while(off<src->bytes){
        const uint64_t left=src->bytes-off;
        const uint32_t n=left>sizeof(chunk)?uint32_t(sizeof(chunk)):uint32_t(left);
        const auto rc=readRange(*src,off,chunk,n);
        if(rc!=Status::Ok)return rc;
        if(!v.feed(chunk,n))return Status::Corrupt;
        off+=n;
    }
    return v.remaining?Status::Corrupt:Status::Ok;
}
Status read(const Source* src,Text* result){
    uint32_t skip=0;
    if(src->bytes>=3){
        uint8_t first[3];
        const auto rc=readRange(*src,0,first,3);
        if(rc!=Status::Ok)return rc;
        if(bom(first,3))skip=3;
    }
    const uint64_t left=src->bytes-skip;
    const uint32_t n=left>result->capacity?result->capacity:uint32_t(left);
    const auto rc=readRange(*src,skip,result->data,n);
    if(rc!=Status::Ok)return rc;
    Validator v{};
    if(!v.feed(reinterpret_cast<const uint8_t*>(result->data),n) || (v.remaining && left==n))return Status::Corrupt;
    result->bytes=n-v.partial;
    result->truncated=left>n;
    return Status::Ok;
}
}
extern "C" int format_txt_main(os::format::Handler* h){
    using namespace os::format;
    if(!h || h->abi!=Abi || h->size!=sizeof(Handler))return 0;
    *h={Abi,sizeof(Handler),Utf8,Kind::Text,Metadata|ReadText|DecodePreview,
        "UTF-8","",text::identify,text::read,text::validate,nullptr,nullptr};
    static_assert(sizeof(text::extensions)<=sizeof(h->extensions));
    memcpy(h->extensions,text::extensions,sizeof(text::extensions));
    return 1;
}
