#pragma once
#include "core/associations.hpp"
#include "apps/app_icons.hpp"
#include "apps/file_icon_kind.hpp"
#include "apps/user_api.hpp"

namespace os::app::association_display {
enum Category { All, Images, Text, Other, CategoryCount };
inline Category category(const char* key){return file_open::image(key)?Images:file_open::text(key)?Text:Other;}
inline bool contains(const char* text,const char* term){
    if(!*term)return true;
    for(;*text;++text){const char* p=text;const char* q=term;while(*p&&*q&&file_open::upper(*p)==file_open::upper(*q)){++p;++q;}if(!*q)return true;}
    return false;
}
inline bool metadata(const Path& path,user::ApplicationMetadataResult& m){
    m={};m.art=-1;
    const user::ApplicationMetadataRequest r{user::address(path.text()),user::address(&m)};
    return user::invoke(user::Call::ApplicationMetadata,user::address(&r))==user::Ok;
}
inline const char* name(const Path& path,user::ApplicationMetadataResult& m){
    return metadata(path,m)?m.name:path.name();
}
inline const char* description(const char* key){
    if(file_open::same(key,".BMP"))return "Bitmap image";
    if(file_open::same(key,".PNG"))return "PNG image";
    if(file_open::same(key,".JPG")||file_open::same(key,".JPEG"))return "JPEG image";
    if(file_open::same(key,".SVG"))return "SVG vector image";
    return category(key)==Text?"Text document":"File type";
}
inline void icon(void (*fill)(int,int,int,int,unsigned),int x,int y,const user::ApplicationMetadataResult& m,int size){
    const int art=m.art;
    if(art>=0)icons::art(fill,x,y,art,size);
    else icons::application(fill,x,y,module::Id::External,size);
}
}
