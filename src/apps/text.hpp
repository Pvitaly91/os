#pragma once
#include <stddef.h>

namespace os::app {
struct TextBuffer {
    static constexpr size_t InitialCapacity=4096;
    char* data;
    size_t length, cursor;
    bool dirty;
    size_t capacity=InitialCapacity;
    size_t anchor=size_t(-1); // no selection; otherwise a UTF-8/CRLF boundary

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
    bool selected() const {return anchor<=length && anchor!=cursor;}
    size_t start() const {return selected() && anchor<cursor?anchor:cursor;}
    size_t end() const {return selected() && anchor>cursor?anchor:cursor;}
    size_t selectionBytes() const {return end()-start();}
    void clearSelection(){anchor=size_t(-1);}
    void move(size_t position,bool extend=false){
        if(extend){if(anchor>length)anchor=cursor;}
        else clearSelection();
        cursor=position<=length?position:length;
    }
    void selectAll(){anchor=0;cursor=length;}
    // Caller reserves storage first and provides disjoint, validated bytes.
    // Failure cannot delete the selection or alter the original document.
    bool replace(const char* bytes,size_t count){
        const size_t first=start(),last=end(),removed=last-first;
        if(length>capacity || count>capacity-(length-removed) || (count && !bytes))return false;
        if(!removed && !count)return true;
        const size_t tail=length-last,newEnd=first+count;
        if(newEnd>last){for(size_t i=tail;i;--i)data[newEnd+i-1]=data[last+i-1];}
        else if(newEnd<last){for(size_t i=0;i<tail;++i)data[newEnd+i]=data[last+i];}
        for(size_t i=0;i<count;++i)data[first+i]=bytes[i];
        length=length-removed+count;cursor=newEnd;clearSelection();
        // A splice can join CR and LF that were previously separate.
        if(cursor && cursor<length && data[cursor-1]=='\r' && data[cursor]=='\n')++cursor;
        dirty=true;return true;
    }
    void erase() {
        if(!selected()){if(!cursor)return;anchor=previous();}
        replace(nullptr,0);
    }
    void eraseForward(){
        if(!selected()){if(cursor==length)return;anchor=next(cursor);}
        replace(nullptr,0);
    }
    bool insert(char c) {
        const char bytes[]={c=='\n'?'\r':c,'\n'};
        return replace(bytes,c=='\n'?2:1);
    }
};
}