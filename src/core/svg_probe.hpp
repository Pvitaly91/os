#pragma once
#include <stdint.h>
#include <string.h>

namespace os::svg {
inline bool space(char c){return c==' '||c=='\t'||c=='\r'||c=='\n';}
struct Span {
    const char* p;const char* end;
    unsigned size()const{return unsigned(end-p);}
    bool empty()const{return p==end;}
    char peek()const{return p==end?0:*p;}
    bool starts(const char* s)const{const unsigned n=unsigned(strlen(s));return size()>=n&&!memcmp(p,s,n);}
    bool take(const char* s){if(!starts(s))return false;p+=strlen(s);return true;}
    void ws(){while(p!=end&&space(*p))++p;}
    bool is(const char* s)const{return size()==strlen(s)&&starts(s);}
    bool until(const char* s){while(!empty()){if(take(s))return true;++p;}return false;}
};
inline bool nameChar(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c==':'||c=='-'||c=='.';}
inline bool prologue(Span& s){
    if(s.starts("\xef\xbb\xbf"))s.p+=3;
    s.ws();
    if(s.take("<?xml")){
        if(!space(s.peek())||!s.until("?>"))return false;
        s.ws();
    }
    while(s.take("<!--")){if(!s.until("-->"))return false;s.ws();}
    return true;
}
inline bool looksLike(const uint8_t* p,unsigned n){
    if(!p||!n)return false;
    Span s{reinterpret_cast<const char*>(p),reinterpret_cast<const char*>(p)+n};
    if(!prologue(s)||!s.take("<svg"))return false;
    return s.peek()=='>'||s.peek()=='/'||space(s.peek());
}
}
