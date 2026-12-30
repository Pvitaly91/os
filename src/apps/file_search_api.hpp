#pragma once
#include "apps/file_properties_api.hpp"
#include "core/file_search_cursor.hpp"

namespace os::search {
struct Ring3 {
    void* allocate(size_t n){return user::allocate(n);}
    void release(void* p){user::release(p);}
    uint32_t drives(){return user::dialogDrives();}
    uint32_t details(const Path& p,user::FileDetails& f){return user::fileDetails(p,f);}
    uint32_t list(const Path& p,uint32_t first,user::FileInfo* rows,uint32_t capacity,user::ListResult& out){
        return user::dialogList(p.text(),first,rows,capacity,&out);}
    uint32_t watch(uint32_t revision,uint32_t mask,user::FileWatchResult& r){return user::fileWatch(revision,mask,r,0);}
};
using FileSearch=Cursor<Ring3>;
inline uint32_t open(const Path& folder){return user::invoke(user::Call::DocSearch,folder.drive()?user::address(folder.text()):0);}
inline uint32_t reveal(const Path& path){return user::invoke(user::Call::SearchReveal,user::address(path.text()));}
}
