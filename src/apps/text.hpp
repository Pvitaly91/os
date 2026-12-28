#pragma once
#include <stddef.h>

namespace os::app {
struct TextBuffer {
    static constexpr size_t InitialCapacity=4096;
    char* data;
    size_t length, cursor;
    bool dirty;
    size_t capacity=InitialCapacity;

    // Accept complete UTF-8, including code points without a VGA glyph.
    // Keep CRLF indivisible when moving, inserting and deleting.
    bool valid(bool prefix=false) const {
        if (length>capacity) return false;
        for (size_t i=0;i<length;) {
            unsigned lead=(unsigned char)data[i++];
            if (lead<128) {
                if (lead==127 || (lead<32 && lead!=9 && lead!=10 && lead!=13)) return false;
                continue;
            }
            if (lead<0xc2 || lead>0xf4) return false;
            unsigned n=lead<0xe0 ? 1 : lead<0xf0 ? 2 : 3;
            if(n>length-i) {
                if(!prefix)return false;
                for(;i<length;++i)if(((unsigned char)data[i]&0xc0)!=0x80)return false;
                return true;
            }
            unsigned cp=lead & (0x3f>>n);
            for (unsigned j=0;j<n;++j) {
                unsigned tail=(unsigned char)data[i++];
                if ((tail&0xc0)!=0x80) return false;
                cp=(cp<<6)|(tail&63);
            }
            if ((n==2 && cp<0x800) || (n==3 && cp<0x10000) ||
                cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff)) return false;
        }
        return true;
    }
    size_t next(size_t i) const {
        if (i>=length) return length;
        if (data[i++]=='\r' && i<length && data[i]=='\n') ++i;
        while (i<length && (data[i]&0xc0)==0x80) ++i;
        return i;
    }
    size_t previous() const {
        if (!cursor) return 0;
        size_t i=cursor-1;
        while (i && (data[i]&0xc0)==0x80) --i;
        if (i && data[i]=='\n' && data[i-1]=='\r') --i;
        return i;
    }
    void erase() {
        if (!cursor) return;
        const size_t start=previous(),count=cursor-start;
        for (size_t i=cursor;i<length;++i) data[i-count]=data[i];
        length-=count;
        cursor=start;
        dirty=true;
    }
    bool insert(char c) {
        const size_t n=c=='\n' ? 2 : 1;
        if (length>capacity || n>capacity-length) return false;
        for (size_t i=length;i>cursor;--i) data[i+n-1]=data[i-1];
        if (n==2) data[cursor++]='\r';
        data[cursor++]=c;
        length+=n;
        dirty=true;
        return true;
    }
};
}
