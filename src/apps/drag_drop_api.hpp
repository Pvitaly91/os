#pragma once
#include "apps/user_api.hpp"
#include "apps/file_selection.hpp"
#include "core/drag_drop.hpp"
namespace os::drag {
inline uint32_t call(const Request& r){return user::invoke(user::Call::DragControl,user::address(&r));}
inline uint32_t acceptFiles(){return call({Register,0,0,0,0,0,0});}
inline uint32_t beginFiles(const app::FileSelection& selection,const Path& path,const Pointer& p){
    const unsigned n=selection.active && selection.contains(path)?selection.count():1;
    if(!path.drive() || path.root() || !n)return user::BadArgument;
    uint32_t bytes=0;
    for(unsigned i=0;i<n;++i){const char* s=n==1?path.text():selection.at(i);
        const auto size=uint32_t(strlen(s)+1);if(size>clipboard::MaxBytes-bytes)return user::BadArgument;bytes+=size;}
    auto* packed=static_cast<char*>(user::allocate(bytes));if(!packed)return user::OutOfMemory;
    unsigned pos=0;for(unsigned i=0;i<n;++i){const char* s=n==1?path.text():selection.at(i);const auto size=uint32_t(strlen(s)+1);memcpy(packed+pos,s,size);pos+=size;}
    const auto rc=call({Begin,user::address(packed),bytes,n,0,p.x,p.y});user::release(packed);return rc;
}
class Drop {
    char* data{};
public:
    Info info{};
    Drop()=default;Drop(const Drop&)=delete;Drop& operator=(const Drop&)=delete;
    ~Drop(){if(data)user::release(data);}
    const char* paths()const{return data;}
    uint32_t receive(){
        auto rc=call({Query,0,0,0,user::address(&info),0,0});if(rc!=user::Ok)return rc;
        if(!info.bytes || info.bytes>clipboard::MaxBytes || !info.items || info.items>clipboard::MaxItems)return user::Invalid;
        data=static_cast<char*>(user::allocate(info.bytes));if(!data){call({Cancel,0,0,0,0,0,0});return user::OutOfMemory;}
        rc=call({Take,user::address(data),info.bytes,0,user::address(&info),0,0});
        if(rc!=user::Ok){user::release(data);data=nullptr;}return rc;
    }
};
}
