#pragma once
#include "core/program.hpp"
#include <string.h>

namespace os::app::file_open {
inline char upper(char c){return c>='a' && c<='z'?char(c-32):c;}
inline bool same(const char* a,const char* b){while(*a && upper(*a)==upper(*b)){++a;++b;}return upper(*a)==upper(*b);}
inline bool extension(const char* name,const char* ext){
    const char* suffix=nullptr;for(auto p=name;*p;++p)if(*p=='.')suffix=p;
    return suffix && same(suffix,ext);
}
inline bool executable(const char* name){return extension(name,".APP");}
inline bool portable(const Path& p){return p.drive() && !p.root() && executable(p.name()) && !systemPath(p);}
inline bool image(const char* name){return extension(name,".BMP") || extension(name,".PNG") || extension(name,".JPG") || extension(name,".JPEG") || extension(name,".SVG");}

inline bool text(const char* name){
    const char* extensions[]={".TXT",".TEXT",".LOG",".MD",".INI",".CFG",".CONF",".CSV",".TSV",".JSON",".XML",".HTML",".HTM",".CSS",".JS",".C",".CPP",".H",".HPP",".ASM",".S",".PY",".YAML",".YML"};
    for(auto e:extensions)if(extension(name,e))return true;
    return same(name,"README") || same(name,"LICENSE") || same(name,"CHANGELOG") || same(name,"MAKEFILE");
}
// Only installed, registered user programs can be executed by the OSM1
// loader. Drivers, libraries and kernel-started SYSTEM services are excluded.
inline module::Id installed(const Path& p) {
#define OS_MODULE(value,symbol,name,role,address,folder) if((module::Folder::folder==module::Folder::APPS || module::Folder::folder==module::Folder::TOOLS || module::Folder::folder==module::Folder::SETTINGS) && module::Role::role==module::Role::Program && same(p.text(),OS_MODULE_PATH(folder,name)))return module::Id::symbol;
#include "core/modules.def"
#undef OS_MODULE
    return {};
}
}

