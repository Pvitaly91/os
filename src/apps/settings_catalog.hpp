#pragma once
#include "core/program.hpp"
#include "core/settings_config.hpp"
#include "apps/file_open.hpp"
#include <string.h>

namespace os::app::settings {
struct SectionEntry {
    char key[32], name[64], program[128];
    unsigned order;
    bool enabled;
    module::Id iconProgram; // visual identity only; launcher still passes the configured path
};
struct Catalog {
    SectionEntry rows[16]{};
    unsigned count=0;
    static bool copy(char* dst,unsigned cap,const char* value) {
        const auto n=strlen(value);
        if(!n || n>=cap)return false;
        memcpy(dst,value,n+1);return true;
    }
    bool parse(const char* text) {
        count=0;unsigned mask=0;SectionEntry* row=nullptr;
        auto complete=[&](){return !row || mask==15;};
        while(*text) {
            char line[192];unsigned n=0;
            while(*text && *text!='\n' && *text!='\r'){if(n+1>=sizeof line)return false;line[n++]=*text++;}
            if(*text=='\r')++text;if(*text=='\n')++text;line[n]=0;
            if(!n || line[0]=='#' || line[0]==';')continue;
            if(n>=9 && !memcmp(line,"[Section.",9) && n>10 && line[n-1]==']') {
                if(!complete() || count>=16)return false;
                line[n-1]=0;row=&rows[count];*row={};mask=0;
                if(!copy(row->key,sizeof row->key,line+9))return false;
                for(unsigned i=0;i<count;++i)if(file_open::same(rows[i].key,row->key))return false;
                ++count;continue;
            }
            if(!row)return false;
            const char* value=strchr(line,'=');if(!value)return false;
            unsigned bit=0;++value;
            if(n>=5 && !memcmp(line,"Name=",5)){bit=1;if(!copy(row->name,sizeof row->name,value))return false;}
            else if(n>=8 && !memcmp(line,"Program=",8)){
                bit=2;if(!copy(row->program,sizeof row->program,value))return false;
                Path p;if(Path::parse(value,p)!=Error::ok)return false;
                if(!file_open::executable(p.name()))return false;
                row->iconProgram=file_open::installed(p);
            }
            else if(n>=8 && !memcmp(line,"Enabled=",8)){bit=4;if(value[1] || (*value!='0' && *value!='1'))return false;row->enabled=*value=='1';}
            else if(n>=6 && !memcmp(line,"Order=",6)){bit=8;if(!*value)return false;unsigned order=0;
                while(*value){if(*value<'0'||*value>'9'||order>999)return false;order=order*10+unsigned(*value++-'0');}row->order=order;}
            else return false;
            if(mask&bit)return false;mask|=bit;
        }
        if(!complete())return false;
        unsigned visible=0;for(unsigned i=0;i<count;++i)if(rows[i].enabled)rows[visible++]=rows[i];
        count=visible;
        for(unsigned i=1;i<count;++i){auto r=rows[i];unsigned j=i;while(j && rows[j-1].order>r.order){rows[j]=rows[j-1];--j;}rows[j]=r;}
        return true;
    }
    const SectionEntry* find(const char* key) const {
        for(unsigned i=0;i<count;++i)if(file_open::same(rows[i].key,key))return &rows[i];
        return nullptr;
    }
};
}
