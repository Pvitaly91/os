#pragma once
#include "core/user_calls.hpp"
#include "core/identity.hpp"
#include "virtual.hpp"
namespace os::x86 {
uint32_t libraryOpen(module::Id,uint32_t abi,user::LibraryView&);
uint32_t libraryInfo(module::Id,uint32_t abi,user::LibraryView&);
bool librariesDetach(uint32_t pid,vm::Directory dir);
bool librariesIdle();
}
