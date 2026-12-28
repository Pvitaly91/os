#pragma once
#include "core/associations.hpp"
#ifdef OS_USER_DOCUMENT
#include "apps/user_api.hpp"
#endif
namespace os::app::associations {
inline bool load(user::AssociationSnapshot& snapshot){
#ifdef OS_USER_DOCUMENT
    return user::invoke(user::Call::AssociationRead,user::address(&snapshot))==user::Ok;
#else
    snapshot={};memcpy(snapshot.text,Defaults,sizeof Defaults);return true;
#endif
}
inline bool resolve(const char* name,Path& target) {
#ifdef OS_USER_DOCUMENT
    user::AssociationTarget result{};
    const user::AssociationLookup query{user::address(name),user::address(&result)};
    return user::invoke(user::Call::AssociationResolve,user::address(&query))==user::Ok &&
        result.path[sizeof result.path-1]==0 && Path::parse(result.path,target)==Error::ok;
#else
    Catalog c;return c.parse(Defaults)&&c.lookup(Defaults,name,target);
#endif
}
}
