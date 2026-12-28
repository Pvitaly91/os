#pragma once
#include "core/user_calls.hpp"
#include "fs/files.hpp"

namespace os::user {
// Status codes are shared by the loader, window broker and Ring 3 clients.
// A cancellation is a dialog result, not a transport failure.
inline bool failed(uint32_t status){return status>=0x80000000u;}
inline const char* apiError(uint32_t status){
    switch(status){
    case Ok:return "Success";
    case BadAddress:case BadArgument:return "Invalid request";
    case Denied:return "Access denied";
    case NoPeer:return "Application or file not found";
    case Unavailable:return "Application or service unavailable";
    case OutOfMemory:return "Not enough memory";
    case WindowLimit:return "Window limit reached; close a window";
    case TaskLimit:return "Process limit reached; close an application";
    case InvalidImage:return "Invalid or damaged application";
    case Busy:return "Resource busy; try again";
    case QueueFull:return "Request queue full";
    case Empty:return "No data available";
    case Timeout:return "Request timed out";
    case Interrupted:return "Operation interrupted";
    case NameInUse:return "Name already in use";
    case Abandoned:return "Resource owner terminated";
    default:return "System API error";
    }
}
inline Error fileError(uint32_t status){
    if(status<=uint32_t(Error::outOfMemory))return Error(status);
    switch(status){
    case BadArgument:case BadAddress:return Error::invalid;
    case Denied:return Error::denied;
    case NoPeer:return Error::notFound;
    case OutOfMemory:return Error::outOfMemory;
    case Busy:case QueueFull:case TaskLimit:case WindowLimit:return Error::busy;
    default:return Error::io;
    }
}
}
