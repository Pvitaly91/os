#pragma once
#include "core/device_inventory.hpp"
#include <string.h>

namespace os::device {
// Grows on demand, never evicts an already discovered entry on allocation
// failure. The incomplete bit is visible to callers. Only the kernel changes
// records at serialized discovery boundaries.
class Registry {
    using Allocate=void*(*)(uint32_t);
    using Release=void(*)(void*);
    Record* records=nullptr;
    uint32_t count=0,capacity=0,flags=0;
public:
    Registry()=default;
    Registry(const Registry&)=delete;
    Registry& operator=(const Registry&)=delete;
    Record* find(uint32_t id){
        for(uint32_t i=0;i<count;++i)if(records[i].id==id)return records+i;
        return nullptr;
    }
    bool add(const Record& r,Allocate alloc,Release release){
        if(!r.id || find(r.id))return false;
        if(count==capacity){
            const uint32_t next=capacity?capacity*2:16;
            if(next<capacity || next>UINT32_MAX/sizeof(Record)){flags|=Incomplete;return false;}
            auto* p=static_cast<Record*>(alloc(next*sizeof(Record)));
            if(!p){flags|=Incomplete;return false;}
            if(records){memcpy(p,records,count*sizeof(Record));release(records);}
            records=p;capacity=next;
        }
        records[count++]=r;return true;
    }
    const Record* at(uint32_t i)const{return i<count?records+i:nullptr;}
    bool erase(uint32_t id){
        auto* p=find(id);if(!p)return false;
        for(auto* q=p+1;q<records+count;++q)q[-1]=*q;
        --count;return true;
    }
    Catalog catalog()const{return {count,flags};}
    void clear(Release release){if(records)release(records);records=nullptr;count=capacity=flags=0;}
};
}
