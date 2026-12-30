#pragma once
#include "core/user_calls.hpp"
#include <string.h>

namespace os::search {
inline constexpr char Notice[]="Open file search";
// Empty text/extension/limits mean unrestricted. Dates use the packed FAT
// date (without the time); both endpoints are inclusive.
struct Filter {
    char name[128]{},extensions[96]{};
    uint64_t minimum{},maximum=~uint64_t(0);
    uint16_t from{},through{};
    bool files=true,folders=true;
};
inline uint32_t character(const char*& p) {
    uint32_t c=uint8_t(*p);if(!c)return 0;++p;
    unsigned n=c>=0xc2&&c<=0xdf?1:c>=0xe0&&c<=0xef?2:c>=0xf0&&c<=0xf4?3:0;
    if(n){const char* q=p;uint32_t v=c&((1u<<(6-n))-1);unsigned i=0;
        for(;i<n && (uint8_t(*q)&0xc0)==0x80;++i,++q)v=(v<<6)|(uint8_t(*q)&63);
        if(i==n){c=v;p=q;}}
    if(c>='A'&&c<='Z')c+=32;
    else if(c>=0x410&&c<=0x42f)c+=32;
    else if(c>=0x400&&c<=0x40f)c+=80;
    return c;
}
inline bool prefix(const char* name,const char* pattern) {
    while(*pattern){if(!*name || character(name)!=character(pattern))return false;}return true;
}
inline bool nameMatches(const char* name,const char* pattern) {
    if(!*pattern)return true;
    if(!strchr(pattern,'*')&&!strchr(pattern,'?')){
        while(*name){if(prefix(name,pattern))return true;character(name);}return false;
    }
    // Iterative wildcard matching: no recursive exponential backtracking.
    const char* star=nullptr;const char* restart=nullptr;
    while(*name){
        if(*pattern=='*'){star=++pattern;restart=name;continue;}
        if(*pattern=='?'){++pattern;character(name);continue;}
        const char* a=name;const char* b=pattern;
        if(*b&&character(a)==character(b)){name=a;pattern=b;continue;}
        if(!star)return false;character(restart);name=restart;pattern=star;
    }
    while(*pattern=='*')++pattern;return !*pattern;
}
inline bool extensionMatches(const char* name,const char* list) {
    if(!*list)return true;
    if(!strcmp(list,"*")||!strcmp(list,"*.*"))return true;
    const char* dot=nullptr;for(auto p=name;*p;++p)if(*p=='.')dot=p+1;
    if(!dot||!*dot)return false;
    while(*list){
        if(*list=='.')++list;const char* end=list;while(*end&&*end!=';')++end;
        auto a=dot,b=list;while(*a&&b<end){if(character(a)!=character(b))break;if(!*a&&b==end)return true;}
        list=*end?end+1:end;
    }
    return false;
}
inline bool number(const char* p,uint64_t& out) {
    if(!*p)return false;uint64_t n=0;
    while(*p){if(*p<'0'||*p>'9')return false;const auto d=unsigned(*p++-'0');
        if(n>(~uint64_t(0)-d)/10)return false;n=n*10+d;}out=n;return true;
}
inline bool date(const char* p,uint16_t& out) {
    if(!*p){out=0;return true;}if(strlen(p)!=10||p[4]!='-'||p[7]!='-')return false;
    for(unsigned i=0;i<10;++i)if(i!=4&&i!=7&&(p[i]<'0'||p[i]>'9'))return false;
    const unsigned y=(p[0]-'0')*1000+(p[1]-'0')*100+(p[2]-'0')*10+p[3]-'0';
    const unsigned m=(p[5]-'0')*10+p[6]-'0',d=(p[8]-'0')*10+p[9]-'0';
    const unsigned days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    if(y<1980||y>2107||!m||m>12||!d||d>days[m-1]+unsigned(m==2&&y%4==0&&(y%100||y%400==0)))return false;
    out=uint16_t(((y-1980)<<9)|(m<<5)|d);return true;
}
inline bool candidate(const Filter& q,const user::FileInfo& f) {
    const bool dir=(f.flags&user::Directory)!=0;
    if(dir?!q.folders:!q.files)return false;
    if(!nameMatches(f.name,q.name))return false;
    // Folder size is not the recursive size. Exclude folders when a size or
    // extension filter is supplied, rather than pretending their size is zero.
    if(dir)return !q.extensions[0]&&!q.minimum&&q.maximum==~uint64_t(0);
    return f.size>=q.minimum&&f.size<=q.maximum&&extensionMatches(f.name,q.extensions);
}
inline bool modified(const Filter& q,uint32_t timestamp) {
    if(!q.from&&!q.through)return true;const auto d=timestamp>>16;
    return d&&(!q.from||d>=q.from)&&(!q.through||d<=q.through);
}
}
