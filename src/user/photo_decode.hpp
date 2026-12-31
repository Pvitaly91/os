#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Small, freestanding, bounded decoders. No kernel graphics/file dependencies.
namespace os::photo {
constexpr uint32_t MaxPixels=4096u*1024u, MaxSide=4096, MaxFile=16u*1024u*1024u;
struct Heap {void* (*allocate)(uint32_t);int (*release)(void*);};
struct Image {uint32_t* pixels=nullptr;unsigned width=0,height=0;};
inline unsigned le16(const uint8_t* p){return unsigned(p[0])|unsigned(p[1])<<8;}
inline uint32_t le32(const uint8_t* p){return le16(p)|uint32_t(le16(p+2))<<16;}
inline unsigned be16(const uint8_t* p){return unsigned(p[0])<<8|p[1];}
inline uint32_t be32(const uint8_t* p){return uint32_t(be16(p))<<16|be16(p+2);}
inline bool dimensions(unsigned w,unsigned h){return w && h && w<=MaxSide && h<=MaxSide && w<=MaxPixels/h;}
inline uint32_t rgb(unsigned r,unsigned g,unsigned b){return (r<<16)|(g<<8)|b;}
inline unsigned clamp(int n){return n<0?0u:n>255?255u:unsigned(n);}
template<class Allocator> inline bool create(const Allocator& heap,Image& im,unsigned w,unsigned h){
    if(!dimensions(w,h))return false;
    auto* pixels=static_cast<uint32_t*>(heap.allocate(w*h*4));
    if(!pixels)return false;im={pixels,w,h};return true;
}
template<class Allocator> inline void discard(const Allocator& heap,Image& im){if(im.pixels)heap.release(im.pixels);im={};}
template<class Allocator> inline bool bmp(const uint8_t* p,unsigned n,const Allocator& heap,Image& im){
    if(n<54 || p[0]!='B' || p[1]!='M')return false;
    const auto off=le32(p+10),dib=le32(p+14),w=le32(p+18),rawH=le32(p+22);
    const bool top=(rawH&0x80000000u)!=0;const auto h=top?0u-rawH:rawH;
    const unsigned bits=le16(p+28);
    if(dib<40 || dib>n-14 || off<14+dib || off>n || le16(p+26)!=1 ||
       (bits!=24 && bits!=32) || le32(p+30)!=0 || !dimensions(w,h))return false;
    const unsigned row=(w*(bits/8)+3)&~3u;
    if(h>(n-off)/row || !create(heap,im,w,h))return false;
    for(unsigned y=0;y<h;++y){auto* src=p+off+(top?y:h-1-y)*row;
        for(unsigned x=0;x<w;++x,src+=bits/8)im.pixels[y*w+x]=rgb(src[2],src[1],src[0]);}
    return true;
}

// Deflate, canonical Huffman tables (RFC1951). No speculative reads.
struct Bits {
    const uint8_t* p;unsigned n,pos=0,hold=0,bits=0;bool bad=false;
    unsigned get(unsigned k){while(bits<k){if(pos>=n){bad=true;return 0;}hold|=unsigned(p[pos++])<<bits;bits+=8;}
        unsigned v=hold&((1u<<k)-1);hold>>=k;bits-=k;return v;}
    void align(){hold=bits=0;}
};
struct Huff {
    unsigned count[16]{},symbol[288]{};
    bool build(const uint8_t* lens,unsigned n){
        if(n>288)return false;memset(count,0,sizeof count);
        for(unsigned i=0;i<n;++i){if(lens[i]>15)return false;++count[lens[i]];}
        int left=1;for(unsigned len=1;len<=15;++len){left=left*2-int(count[len]);if(left<0)return false;}
        unsigned offsets[16]{};for(unsigned l=1;l<15;++l)offsets[l+1]=offsets[l]+count[l];
        for(unsigned i=0;i<n;++i)if(lens[i])symbol[offsets[lens[i]]++]=i;
        return count[0]!=n;
    }
    int read(Bits& b)const{
        unsigned code=0,first=0,index=0;
        for(unsigned l=1;l<=15;++l){code|=b.get(1);if(b.bad)return -1;
            if(code>=first && code-first<count[l])return int(symbol[index+code-first]);
            index+=count[l];first=(first+count[l])<<1;code<<=1;}
        return -1;
    }
};
inline bool inflate(const uint8_t* src,unsigned n,uint8_t* out,unsigned size){
    if(n<6 || (src[0]&15)!=8 || (src[0]>>4)>7 || (unsigned(src[0])*256+src[1])%31 || (src[1]&32))return false;
    Bits b{src+2,n-6};unsigned pos=0,final=0;
    const unsigned lb[]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    const unsigned le[]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    const unsigned db[]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    do{
        final=b.get(1);unsigned type=b.get(2);if(b.bad)return false;
        if(type==0){
            b.align();unsigned len=b.get(16),inv=b.get(16);if(b.bad || (len^inv)!=65535 || len>size-pos)return false;
            while(len--)out[pos++]=uint8_t(b.get(8));if(b.bad)return false;continue;
        }
        if(type==3)return false;
        uint8_t lengths[320]{};unsigned nl=288,nd=32;Huff lit{},dist{};
        if(type==1){for(unsigned i=0;i<nl;++i)lengths[i]=i<144?8:i<256?9:i<280?7:8;
            for(unsigned i=0;i<nd;++i)lengths[nl+i]=5;}
        else {
            nl=b.get(5)+257;nd=b.get(5)+1;unsigned nc=b.get(4)+4;if(nl>286 || nd>32)return false;
            const unsigned order[]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            uint8_t cl[19]{};for(unsigned i=0;i<nc;++i)cl[order[i]]=uint8_t(b.get(3));
            Huff code{};if(b.bad || !code.build(cl,19))return false;
            unsigned i=0;while(i<nl+nd){
                const int v=code.read(b);if(v<0)return false;
                if(v<16){lengths[i++]=uint8_t(v);continue;}
                if(v==16 && !i)return false;
                const unsigned repeat=v==16?b.get(2)+3:v==17?b.get(3)+3:b.get(7)+11;
                if(b.bad || repeat>nl+nd-i)return false;
                const uint8_t value=v==16?lengths[i-1]:0;for(unsigned k=0;k<repeat;++k)lengths[i++]=value;
            }
        }
        if(!lengths[256] || !lit.build(lengths,nl))return false;
        const bool distances=dist.build(lengths+nl,nd);
        for(;;){
            int s=lit.read(b);if(s<0)return false;
            if(s<256){if(pos>=size)return false;out[pos++]=uint8_t(s);continue;}
            if(s==256)break;
            if(s>285 || !distances)return false;
            unsigned len=lb[s-257]+b.get(le[s-257]);int d=dist.read(b);
            if(d<0 || d>=30)return false;
            unsigned back=db[d]+b.get(d<4?0:unsigned(d/2-1));
            if(b.bad || back>pos || len>size-pos)return false;
            while(len--){out[pos]=out[pos-back];++pos;}
        }
    }while(!final);
    if(pos!=size)return false;
    unsigned a=1,c=0;for(unsigned i=0;i<size;++i){a=(a+out[i])%65521;c=(c+a)%65521;}
    return ((c<<16)|a)==be32(src+n-4);
}
inline uint32_t crc(const uint8_t* p,unsigned n){
    uint32_t v=0xffffffffu;while(n--){v^=*p++;for(int i=0;i<8;++i)v=(v>>1)^(0xedb88320u&uint32_t(0-int(v&1)));}return ~v;
}
inline unsigned paeth(unsigned a,unsigned b,unsigned c){
    int p=int(a)+int(b)-int(c),pa=p-int(a),pb=p-int(b),pc=p-int(c);
    if(pa<0)pa=-pa;if(pb<0)pb=-pb;if(pc<0)pc=-pc;
    return pa<=pb && pa<=pc?a:pb<=pc?b:c;
}
template<class Allocator> inline bool png(const uint8_t* p,unsigned n,const Allocator& heap,Image& im){
    const uint8_t signature[]={137,80,78,71,13,10,26,10};
    if(n<33 || memcmp(p,signature,8))return false;
    unsigned w=0,h=0,channels=0,kind=0,used=0,offset=8;
    uint8_t palette[768]{},alpha[256];memset(alpha,255,sizeof alpha);
    unsigned colors=0;bool ended=false,seenData=false,closedData=false;
    auto* stream=static_cast<uint8_t*>(heap.allocate(n));if(!stream)return false;
    while(offset<=n-12){
        const unsigned len=be32(p+offset);const auto* name=p+offset+4;const auto* data=name+4;
        if(len>n-offset-12 || crc(name,len+4)!=be32(data+len))break;
        if(!memcmp(name,"IHDR",4)){
            if(offset!=8 || len!=13)break;
            w=be32(data);h=be32(data+4);kind=data[9];
            channels=kind==0||kind==3?1:kind==2?3:kind==4?2:kind==6?4:0;
            if(!dimensions(w,h) || !channels || data[8]!=8 || data[10] || data[11] || data[12])break;
        }else if(!channels)break;
        else if(!memcmp(name,"PLTE",4)){
            if(seenData || !len || len>768 || len%3)break;colors=len/3;memcpy(palette,data,len);
        }else if(!memcmp(name,"tRNS",4)){
            if(seenData || kind!=3 || len>colors)break;memcpy(alpha,data,len);
        }else if(!memcmp(name,"IDAT",4)){
            if(closedData || (kind==3 && !colors))break;
            memcpy(stream+used,data,len);used+=len;seenData=true;
        }else if(!memcmp(name,"IEND",4)){
            if(!len && used && offset+12==n)ended=true;break;
        }else{
            if(!(name[0]&32))break; // unsupported critical chunk
            if(seenData)closedData=true;
        }
        offset+=len+12;
    }
    if(!ended){heap.release(stream);return false;}
    const unsigned row=w*channels+1,bytes=row*h;
    auto* raw=static_cast<uint8_t*>(heap.allocate(bytes));
    if(!raw){heap.release(stream);return false;}
    bool ok=inflate(stream,used,raw,bytes);heap.release(stream);
    if(ok)ok=create(heap,im,w,h);
    for(unsigned y=0;ok && y<h;++y){
        uint8_t* line=raw+y*row+1;const unsigned filter=line[-1];
        if(filter>4){ok=false;break;}
        for(unsigned x=0;x<row-1;++x){
            const unsigned a=x>=channels?line[x-channels]:0,b=y?(line-row)[x]:0,c=y&&x>=channels?(line-row)[x-channels]:0;
            line[x]=uint8_t(line[x]+(filter==1?a:filter==2?b:filter==3?(a+b)/2:filter==4?paeth(a,b,c):0));
        }
        for(unsigned x=0;x<w;++x){const auto* s=line+x*channels;unsigned r,g,b,a=255;
            if(kind==3){if(*s>=colors){ok=false;break;}r=palette[*s*3];g=palette[*s*3+1];b=palette[*s*3+2];a=alpha[*s];}
            else if(kind==0 || kind==4){r=g=b=*s;if(kind==4)a=s[1];}
            else{r=s[0];g=s[1];b=s[2];if(kind==6)a=s[3];}
            // Alpha over a neutral canvas, not an undefined transparent surface.
            im.pixels[y*w+x]=rgb((r*a+224*(255-a))/255,(g*a+224*(255-a))/255,(b*a+224*(255-a))/255);
        }
    }
    heap.release(raw);if(!ok)discard(heap,im);return ok;
}
// Baseline sequential JPEG, one interleaved scan, grayscale or YCbCr.
// Entropy parser consumes byte stuffing and restart markers explicitly.
struct JBits {
    const uint8_t* p;unsigned n,pos=0,bits=0,hold=0;bool bad=false;
    unsigned get(unsigned len){
        unsigned v=0;while(len--){
            if(!bits){
                if(pos>=n){bad=true;return 0;}hold=p[pos++];
                if(hold==255){if(pos>=n || p[pos++]!=0){bad=true;return 0;}}
                bits=8;
            }
            v=(v<<1)|((hold>>--bits)&1);
        }return v;
    }
    bool marker(unsigned code){bits=0;if(pos>=n || p[pos++]!=255)return false;
        while(pos<n && p[pos]==255)++pos;return pos<n && p[pos++]==code;}
};
struct JHuff {
    unsigned count[17]{};uint8_t symbols[256]{};bool ready=false;
    bool readTable(const uint8_t* p,unsigned n,unsigned& used){
        if(n<16)return false;unsigned total=0;int available=1;
        for(unsigned i=1;i<=16;++i){count[i]=p[i-1];total+=count[i];available=2*available-int(count[i]);if(available<0)return false;}
        if(!total || total>256 || total>n-16)return false;
        memcpy(symbols,p+16,total);used=16+total;ready=true;return true;
    }
    int read(JBits& b)const{
        unsigned code=0,first=0,ind=0;
        for(unsigned len=1;len<=16;++len){code=(code<<1)|b.get(1);if(b.bad)return -1;
            if(code>=first && code-first<count[len])return symbols[ind+code-first];
            ind+=count[len];first=(first+count[len])<<1;}
        return -1;
    }
};
inline int signedBits(JBits& b,unsigned len){
    if(!len)return 0;const unsigned v=b.get(len);return v<(1u<<(len-1))?int(v)-int((1u<<len)-1):int(v);
}
inline constexpr uint8_t zigzag[]={0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,
    12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,35,42,49,56,
    57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};
inline void idct(const int* coeff,uint8_t* result){
    // C(u)*cos((2*x+1)*u*pi/16)*1024, nearest integer.
    static constexpr int m[8][8]={
        {724,1004,946,851,724,569,392,200},
        {724,851,392,-200,-724,-1004,-946,-569},
        {724,569,-392,-1004,-724,200,946,851},
        {724,200,-946,-569,724,851,-392,-1004},
        {724,-200,-946,569,724,-851,-392,1004},
        {724,-569,-392,1004,-724,-200,946,-851},
        {724,-851,392,200,-724,1004,-946,569},
        {724,-1004,946,-851,724,-569,392,-200}
    };
    bool flat=true;for(unsigned i=1;i<64;++i)if(coeff[i]){flat=false;break;}
    if(flat){memset(result,clamp((coeff[0]+4)/8+128),64);return;}
    int tmp[64];for(unsigned u=0;u<8;++u)for(unsigned x=0;x<8;++x){
        int s=0;for(unsigned v=0;v<8;++v)s+=coeff[u*8+v]*m[x][v];tmp[u*8+x]=s/1024;
    }
    for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x){
        int s=0;for(unsigned u=0;u<8;++u)s+=tmp[u*8+x]*m[y][u];
        result[y*8+x]=uint8_t(clamp((s+(s>=0?2048:-2048))/4096+128));
    }
}
struct JComp {
    unsigned id=0,h=0,v=0,q=0,dc=0,ac=0;int predictor=0;
    uint8_t samples[16*64]{};
};
inline bool jpegBlock(JBits& bits,JComp& c,const JHuff* huff,const uint16_t* quant,uint8_t* output){
    int coeff[64]{};const int dc=huff[c.dc].read(bits);
    if(dc<0 || dc>11)return false;
    c.predictor+=signedBits(bits,unsigned(dc));
    if(c.predictor< -2048 || c.predictor>2047)return false;
    coeff[0]=c.predictor*int(quant[0]);if(coeff[0]< -32768 || coeff[0]>32767)return false;
    unsigned k=1;
    while(k<64){
        const int s=huff[4+c.ac].read(bits);if(s<0)return false;
        if(s==0)break;
        const unsigned size=s&15,run=unsigned(s)>>4;
        if(!size){if(run!=15 || k+16>64)return false;k+=16;continue;}
        if(size>10 || k+run>=64)return false;k+=run;
        const int v=signedBits(bits,size)*int(quant[zigzag[k]]);
        if(v< -32768 || v>32767)return false;
        coeff[zigzag[k++]]=v;
    }
    if(bits.bad)return false;idct(coeff,output);return true;
}
template<class Allocator> inline bool jpeg(const uint8_t* p,unsigned n,const Allocator& heap,Image& im){
    if(n<4 || p[0]!=255 || p[1]!=216)return false;
    uint16_t quant[4][64]{};bool qReady[4]{};
    JHuff ht[8]{};JComp c[3]{};unsigned w=0,h=0,nc=0,mh=0,mv=0,restart=0,pos=2;
    while(pos<n){
        if(p[pos++]!=255)return false;while(pos<n && p[pos]==255)++pos;if(pos>=n)return false;
        const unsigned marker=p[pos++];if(pos+2>n)return false;const unsigned len=be16(p+pos);pos+=2;
        if(len<2 || len-2>n-pos)return false;const auto* data=p+pos;const unsigned bytes=len-2;pos+=bytes;
        if(marker==0xdb){
            unsigned i=0;while(i<bytes){unsigned id=data[i++];
                if(id>3 || bytes-i<64)return false;
                for(unsigned j=0;j<64;++j){if(!data[i])return false;quant[id][zigzag[j]]=data[i++];}qReady[id]=true;}
        }else if(marker==0xc4){
            unsigned i=0;while(i<bytes){unsigned id=data[i++];if((id&15)>3 || (id>>4)>1)return false;
                unsigned used=0;if(!ht[(id>>4)*4+(id&15)].readTable(data+i,bytes-i,used))return false;i+=used;}
        }else if(marker==0xc0){
            if(nc || bytes<6 || data[0]!=8)return false;
            h=be16(data+1);w=be16(data+3);nc=data[5];
            if(!dimensions(w,h) || (nc!=1 && nc!=3) || bytes!=6+nc*3)return false;
            unsigned blocks=0;
            for(unsigned i=0;i<nc;++i){auto& cc=c[i];cc.id=data[6+i*3];cc.h=data[7+i*3]>>4;cc.v=data[7+i*3]&15;cc.q=data[8+i*3];
                if(cc.id!=i+1 || !cc.h || cc.h>4 || !cc.v || cc.v>4 || cc.q>3)return false;
                if(cc.h>mh)mh=cc.h;if(cc.v>mv)mv=cc.v;blocks+=cc.h*cc.v;}
            if(blocks>10 || (nc==1 && blocks!=1))return false;
            for(unsigned i=0;i<nc;++i)if(mh%c[i].h || mv%c[i].v)return false;
        }else if(marker==0xdd){
            if(bytes!=2)return false;restart=be16(data);
        }else if(marker==0xda){
            if(!nc || bytes!=1+2*nc+3 || data[0]!=nc || data[bytes-3]!=0 || data[bytes-2]!=63 || data[bytes-1]!=0)return false;
            unsigned order[3]{};unsigned mask=0;
            for(unsigned i=0;i<nc;++i){
                unsigned id=data[1+2*i];if(!id || id>nc || (mask&(1u<<id)))return false;mask|=1u<<id;order[i]=id-1;
                auto& cc=c[id-1];cc.dc=data[2+2*i]>>4;cc.ac=data[2+2*i]&15;
                if(cc.dc>3 || cc.ac>3 || !ht[cc.dc].ready || !ht[4+cc.ac].ready || !qReady[cc.q])return false;
            }
            if(!create(heap,im,w,h))return false;
            JBits bits{p+pos,n-pos};bool ok=true;unsigned mcu=0;
            for(unsigned y=0;ok && y<h;y+=8*mv)for(unsigned x=0;ok && x<w;x+=8*mh){
                if(restart && mcu && mcu%restart==0){
                    if(!bits.marker(0xd0+((mcu/restart-1)&7))){ok=false;break;}
                    for(unsigned i=0;i<nc;++i)c[i].predictor=0;
                }
                ++mcu;
                for(unsigned i=0;ok && i<nc;++i){auto& cc=c[order[i]];
                    for(unsigned block=0;ok && block<cc.h*cc.v;++block)
                        ok=jpegBlock(bits,cc,ht,quant[cc.q],cc.samples+block*64);
                }
                if(!ok)break;
                for(unsigned dy=0;dy<8*mv && y+dy<h;++dy)for(unsigned dx=0;dx<8*mh && x+dx<w;++dx){
                    int sample[3]={0,128,128};
                    for(unsigned i=0;i<nc;++i){auto& cc=c[i];unsigned sx=dx*cc.h/mh,sy=dy*cc.v/mv;
                        sample[i]=cc.samples[((sy/8)*cc.h+sx/8)*64+(sy%8)*8+sx%8];}
                    int yy=sample[0],cb=sample[1]-128,cr=sample[2]-128;
                    im.pixels[(y+dy)*w+x+dx]=rgb(clamp(yy+1436*cr/1024),clamp(yy-(352*cb+731*cr)/1024),clamp(yy+1815*cb/1024));
                }
            }
            if(!ok || !bits.marker(0xd9)){discard(heap,im);return false;}
            return true;
        }else if((marker>=0xc0 && marker<=0xcf) || marker==0xd9)return false;
        // APPn and COM are ignored; no EXIF orientation or ICC transformation.
    }
    return false;
}
inline bool decode(const uint8_t* p,unsigned n,const Heap& heap,Image& im){
    if(!p || n<2 || n>MaxFile || im.pixels)return false;
    if(p[0]=='B' && p[1]=='M')return bmp(p,n,heap,im);
    if(p[0]==137 && p[1]==80)return png(p,n,heap,im);
    if(p[0]==255 && p[1]==216)return jpeg(p,n,heap,im);
    return false;
}
}
