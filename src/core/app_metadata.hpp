#pragma once
#include "core/identity.hpp"
#include <stddef.h>
namespace os::module {
constexpr unsigned MetadataOffset=3968,MetadataBytes=128;
constexpr uint32_t MetadataMagic=0x4d505041u; // APPM
struct PortableMetadata {char name[112]{};int art=-1;};
inline uint32_t metadataWord(const uint8_t* p,unsigned i){
    return uint32_t(p[i])|(uint32_t(p[i+1])<<8)|(uint32_t(p[i+2])<<16)|(uint32_t(p[i+3])<<24);
}
inline bool portableMetadata(const uint8_t* p,size_t n,PortableMetadata& m){
    m={};
    if(!p || n<4096 || metadataWord(p,0)!=0x314d534fu ||
       metadataWord(p,24)!=uint32_t(Id::External) || metadataWord(p,28)!=uint32_t(Role::Program) ||
       metadataWord(p,40)>(MetadataOffset-44)/4)return false;
    const auto* q=p+MetadataOffset;
    if(metadataWord(q,0)!=MetadataMagic || metadataWord(q,4)!=1)return false;
    const uint32_t art=metadataWord(q,8);
    if(art!=0xffffffffu && (art>=ArtCount || art==ShortcutArt))return false;
    unsigned i=0;for(;i<sizeof m.name && q[16+i];++i){
        if(q[16+i]<32 || q[16+i]>126)return false;
    }
    if(!i || i==sizeof m.name)return false;
    for(unsigned j=0;j<i;++j)m.name[j]=char(q[16+j]);
    m.art=art==0xffffffffu?-1:int(art);return true;
}
}