#pragma once
#include "core/identity.hpp"
#include <stddef.h>
namespace os::module {
constexpr unsigned MetadataOffset=3968,MetadataBytes=128;
constexpr uint32_t MetadataMagic=0x4d505041u; // APPM
struct PortableMetadata {char name[112]{};int art=-1;char version[24]{},author[40]{},extensions[96]{};};
inline uint32_t metadataWord(const uint8_t* p,unsigned i){
    return uint32_t(p[i])|(uint32_t(p[i+1])<<8)|(uint32_t(p[i+2])<<16)|(uint32_t(p[i+3])<<24);
}
inline bool portableMetadata(const uint8_t* p,size_t n,PortableMetadata& m){
    m={};
    if(!p || n<4096 || metadataWord(p,0)!=0x314d534fu ||
       metadataWord(p,24)!=uint32_t(Id::External) || metadataWord(p,28)!=uint32_t(Role::Program) ||
       metadataWord(p,40)>(MetadataOffset-44)/4)return false;
    const auto* q=p+MetadataOffset;
    const auto format=metadataWord(q,4);
    if(metadataWord(q,0)!=MetadataMagic || (format!=1 && format!=2))return false;
    const uint32_t art=metadataWord(q,8);
    if(art!=0xffffffffu && (art>=ArtCount || art==ShortcutArt))return false;
    unsigned pos=16;
    auto field=[&](char* out,unsigned cap){unsigned i=0;while(pos<MetadataBytes && q[pos]){if(i+1>=cap || q[pos]<32 || q[pos]>126)return false;out[i++]=char(q[pos++]);}if(pos>=MetadataBytes)return false;out[i]=0;++pos;return true;};
    if(!field(m.name,sizeof m.name)||!m.name[0])return false;
    if(format==2 && (!field(m.version,sizeof m.version)||!field(m.author,sizeof m.author)||!field(m.extensions,sizeof m.extensions)))return false;
    m.art=art==0xffffffffu?-1:int(art);return true;
}
}
