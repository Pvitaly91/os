#pragma once
#include "core/program.hpp"
#include "apps/file_open.hpp"
#include <string.h>

namespace os::app::associations {
constexpr char ConfigPath[]="C:\\OS\\Configs\\assoc.cfg";
constexpr char Editor[]="C:\\OS\\Apps\\editor.app";
constexpr unsigned MaxRules=64, KeySize=24, TargetSize=user::AssociationTargetCapacity;
inline constexpr char Defaults[]=
    "Version=1\n"
#define TEXT_RULE(key) key "=C:\\OS\\Apps\\editor.app\n"
    TEXT_RULE(".TXT") TEXT_RULE(".TEXT") TEXT_RULE(".LOG") TEXT_RULE(".MD") TEXT_RULE(".INI") TEXT_RULE(".CFG")
    TEXT_RULE(".CONF") TEXT_RULE(".CSV") TEXT_RULE(".TSV") TEXT_RULE(".JSON") TEXT_RULE(".XML") TEXT_RULE(".HTML")
    TEXT_RULE(".HTM") TEXT_RULE(".CSS") TEXT_RULE(".JS") TEXT_RULE(".C") TEXT_RULE(".CPP") TEXT_RULE(".H")
    TEXT_RULE(".HPP") TEXT_RULE(".ASM") TEXT_RULE(".S") TEXT_RULE(".PY") TEXT_RULE(".YAML") TEXT_RULE(".YML")
    TEXT_RULE("README") TEXT_RULE("LICENSE") TEXT_RULE("CHANGELOG") TEXT_RULE("MAKEFILE")
#undef TEXT_RULE
#define PHOTO_RULE(key) key "=D:\\Apps\\Photo.app\n"
    PHOTO_RULE(".BMP") PHOTO_RULE(".PNG") PHOTO_RULE(".JPG") PHOTO_RULE(".JPEG") PHOTO_RULE(".SVG")
#undef PHOTO_RULE
    ;
inline bool reserved(const char* key) {
    return file_open::same(key,".APP") || file_open::same(key,".LNK") || file_open::same(key,".LIB") || file_open::same(key,".DRV");
}
inline bool validKey(const char* key){
    if(!*key || strlen(key)>=KeySize || reserved(key))return false;
    if(*key=='.')++key;
    if(!*key)return false;
    for(;*key;++key){char c=file_open::upper(*key);if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return false;}
    return true;
}
inline bool keyFor(const char* filename,char (&key)[KeySize]){
    const char* suffix=filename;for(const char* p=filename;*p;++p)if(*p=='.')suffix=p;
    const unsigned n=unsigned(strlen(suffix));if(!n || n>=KeySize || !validKey(suffix))return false;
    for(unsigned i=0;i<n;++i)key[i]=file_open::upper(suffix[i]);key[n]=0;return true;
}
inline bool validTarget(const char* target){
    if(strlen(target)>=TargetSize)return false;
    Path p;if(Path::parse(target,p)!=Error::ok || !file_open::same(p.text(),target) || !file_open::executable(p.name()))return false;
    return file_open::same(target,Editor) || file_open::portable(p);
}
struct Row {uint16_t key,program,keyBytes,programBytes;};
struct Catalog {
    Row rows[MaxRules];unsigned count=0;
    static void copy(char* out,const char* source,unsigned bytes){memcpy(out,source,bytes);out[bytes]=0;}
    void get(const char* raw,unsigned i,char* key,char* program) const {
        const auto& r=rows[i];copy(key,raw+r.key,r.keyBytes);copy(program,raw+r.program,r.programBytes);
    }
    bool parse(const char* raw){
        count=0;
        if(!raw)return false;for(unsigned i=0;i<9;++i)if(raw[i]!="Version=1"[i])return false;
        unsigned pos=9;if(raw[pos]=='\r')++pos;if(raw[pos++]!='\n')return false;
        while(raw[pos]){
            const unsigned start=pos;while(raw[pos] && raw[pos]!='=' && raw[pos]!='\r' && raw[pos]!='\n')++pos;
            const unsigned kn=pos-start;if(raw[pos]!='=' || !kn || kn>=KeySize || count>=MaxRules)return false;
            unsigned path=++pos;while(raw[pos] && raw[pos]!='\r' && raw[pos]!='\n')++pos;
            const unsigned pn=pos-path;if(!pn || pn>=TargetSize)return false;
            char key[KeySize],program[TargetSize];copy(key,raw+start,kn);copy(program,raw+path,pn);
            if(!validKey(key)||!validTarget(program))return false;
            for(unsigned i=0;i<count;++i){char old[KeySize];copy(old,raw+rows[i].key,rows[i].keyBytes);if(file_open::same(key,old))return false;}
            rows[count++]={uint16_t(start),uint16_t(path),uint16_t(kn),uint16_t(pn)};
            if(raw[pos]=='\r')++pos;if(raw[pos++]!='\n')return false;
        }
        return true;
    }
    bool lookup(const char* raw,const char* name,Path& target) const {
        const char* dot=nullptr;for(auto at=name;*at;++at)if(*at=='.')dot=at;if(dot&&reserved(dot))return false;
        for(unsigned i=0;i<count;++i){char key[KeySize];copy(key,raw+rows[i].key,rows[i].keyBytes);
            if(file_open::same(key,key[0]=='.'?(dot?dot:""):name)){
                char program[TargetSize];copy(program,raw+rows[i].program,rows[i].programBytes);return Path::parse(program,target)==Error::ok;
            }
        }
        return false;
    }
};
// Rebuild into a distinct snapshot; validation is also repeated by the kernel.
inline bool change(const char* raw,unsigned selected,const char* key,const char* program,bool remove,char* out){
    Catalog c;if(!c.parse(raw) || (remove && selected>=c.count))return false;
    if(!remove && (!validKey(key)||!validTarget(program)))return false;
    unsigned pos=10;memcpy(out,"Version=1\n",10);
    auto add=[&](const char* k,const char* p){
        unsigned a=unsigned(strlen(k)),b=unsigned(strlen(p));
        if(pos+a+b+2>=user::AssociationCapacity)return false;
        memcpy(out+pos,k,a);pos+=a;out[pos++]='=';memcpy(out+pos,p,b);pos+=b;out[pos++]='\n';return true;
    };
    for(unsigned i=0;i<c.count;++i){char k[KeySize],p[TargetSize];c.get(raw,i,k,p);
        if(i==selected){if(!remove&&!add(key,program))return false;}else if(!add(k,p))return false;
    }
    if(selected>=c.count && !remove && !add(key,program))return false;
    out[pos]=0;return c.parse(out);
}
}
