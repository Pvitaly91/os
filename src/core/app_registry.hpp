#pragma once
#include "core/associations.hpp"
#include "core/app_metadata.hpp"
namespace os::app::registry {
inline constexpr char ConfigPath[]="C:\\OS\\Configs\\apps.cfg";
inline constexpr char Defaults[]="Version=1\nD:\\Apps\\Photo.app\n";
inline constexpr char StartNotice[]="Open application launcher";
inline bool builtin(const Path& p){return module::location(file_open::installed(p))==module::Folder::APPS;}
inline bool validPath(const Path& p){return file_open::portable(p)&&!recyclePath(p);}
// Paths are stored one per line, not names/metadata; metadata is read from the
// current executable, making moved/deleted/replaced apps visible as such.
inline bool next(const char*& pos,Path& p){
    char raw[PathCapacity];unsigned n=0;while(*pos&&*pos!='\n'){if(n+1>=sizeof raw||uint8_t(*pos)<32)return false;raw[n++]=*pos++;}
    if(!n||*pos!='\n')return false;raw[n]=0;++pos;
    return Path::parse(raw,p)==Error::ok&&file_open::same(raw,p.text())&&validPath(p);
}
inline bool contains(const char* text,const Path& find){const char* p=text+10;while(*p){Path row;if(!next(p,row))return false;if(file_open::same(row.text(),find.text()))return true;}return false;}
inline bool valid(const char* text){
    if(!text)return false;for(unsigned i=0;i<10;++i)if(text[i]!="Version=1\n"[i])return false;const char* p=text+10;
    while(*p){auto before=p;Path row;if(!next(p,row))return false;const char* q=text+10;while(q<before){Path other;if(!next(q,other)||file_open::same(row.text(),other.text()))return false;}}return true;
}
inline bool update(const char* source,const Path& path,bool add,char* out){
    if(!valid(source)||!validPath(path))return false;unsigned at=10;memcpy(out,source,10);
    auto append=[&](const Path& p){auto n=unsigned(strlen(p.text()));if(n+at+2>user::AppRegistryCapacity)return false;memcpy(out+at,p.text(),n);at+=n;out[at++]='\n';return true;};
    const char* pos=source+10;bool present=false;while(*pos){Path p;if(!next(pos,p))return false;const bool match=file_open::same(p.text(),path.text());if(match)present=true;if((!match||add)&&!append(p))return false;}
    if(add&&!present&&!append(path))return false;out[at]=0;return true;
}
// Accept extension declarations only, never executable or library types.
template<class F> bool extensions(const char* raw,F accept){
    while(*raw){char key[associations::KeySize];unsigned n=0;key[n++]='.';if(*raw=='.')++raw;
        while(*raw&&*raw!=';'){if(n+1>=sizeof key)return false;key[n++]=file_open::upper(*raw++);}key[n]=0;
        if(!associations::validKey(key)||!accept(key))return false;
        if(*raw==';'){++raw;if(!*raw)return false;}
    }return true;
}
}
