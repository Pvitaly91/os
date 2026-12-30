#pragma once
#include "apps/settings_catalog.hpp"
#include "apps/user_api.hpp"

namespace os::app::settings {
inline bool load(Catalog& catalog) {
    user::SettingsCatalog wire{};
    return user::invoke(user::Call::SettingsCatalog,user::address(&wire))==user::Ok &&
           wire.text[sizeof wire.text-1]==0 && catalog.parse(wire.text);
}
inline uint32_t open(const SectionEntry* row) {
    return row?user::invoke(user::Call::SettingsLaunch,user::address(row->program)):user::NoPeer;
}
inline uint32_t embed(const SectionEntry& row,unsigned index) {
    const user::SettingsEmbedRequest r{user::address(row.program),index};
    return user::invoke(user::Call::SettingsEmbed,user::address(&r));
}
inline unsigned hostedIndex(){return user::invoke(user::Call::SettingsHosted);}
inline bool selectHosted(unsigned index){return user::invoke(user::Call::SettingsSelect,index)==user::Ok;}
// Other user applications resolve a stable section key without knowing its path.
inline uint32_t SettingsOpen(const char* key) {
    Catalog catalog;
    return load(catalog)?open(catalog.find(key)):user::BadArgument;
}
}
