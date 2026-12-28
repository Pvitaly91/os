#pragma once
#include "apps/file_open.hpp"
#include "core/app_metadata.hpp"
namespace os::app {
inline bool readApplicationMetadata(const Storage& fs,const Path& p,module::PortableMetadata& m){
    m={};
    const auto registered=module::metadata(file_open::installed(p));
    if(registered.name){
        memcpy(m.name,registered.name,strlen(registered.name)+1);m.art=registered.art;return true;
    }
    if(!file_open::portable(p) || !fs.read)return false;
    uint8_t head[4096];size_t count=0;
    return fs.read(p,head,sizeof head,count,0)==Error::ok && module::portableMetadata(head,count,m);
}
}