#pragma once
#include "apps/user_libraries.hpp"
#include "core/format_api.hpp"
namespace os::user {
// The mapping belongs to the process; closing a format session does not
// unmap the shared executable pages or invalidate other clients.
template<class T> inline bool formatEntry(const LibraryView& view,T function){
    const auto p=reinterpret_cast<uint32_t>(function);
    return p>=view.base && p-view.base>=4096 && p-view.base<view.readOnlyBytes;
}
inline format::Status formatLoadError(uint32_t rc){
    using format::Status;
    switch(rc){
    case Ok:return Status::Ok;
    case OutOfMemory:return Status::NoMemory;
    case NoPeer:return Status::Missing;
    case Interrupted:return Status::Cancelled;
    case Unavailable:return Status::Io;
    default:return Status::Incompatible;
    }
}
inline format::Status formatOpenStatus(format::Api& out){
    out={};
    LibraryView view{};
    const auto rc=formatLoadError(libraryOpen(module::Id::Format,view));
    if(rc!=format::Status::Ok)return rc;
    if(!validLibrary(view,module::Id::Format))return format::Status::Incompatible;
    format::Api table{format::Abi,sizeof(out)};
    if(!reinterpret_cast<format::Start>(view.entry)(&table) || !format::validApi(table) ||
       !formatEntry(view,table.probe) || !formatEntry(view,table.open) ||
       !formatEntry(view,table.getInfo) || !formatEntry(view,table.close) ||
       !formatEntry(view,table.readText) || !formatEntry(view,table.decodePreview) ||
       !formatEntry(view,table.decodeImage) || !formatEntry(view,table.validateText))return format::Status::Incompatible;
    out=table;
    return format::Status::Ok;
}
inline bool openFormat(format::Api& out){
    return formatOpenStatus(out)==format::Status::Ok;
}
}
