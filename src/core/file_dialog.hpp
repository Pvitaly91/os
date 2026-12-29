#pragma once
#include "core/gdi_api.h"
#include "core/devices.h"
#include "core/user_calls.hpp"

namespace os::user {
// Process-local GUI.LIB interface. The dialog chooses a path, never reads or
// modifies a document. Applications retain their normal filesystem rights.
enum FileDialogMode : uint32_t { FileOpen=1, FileSave=2 };
// Opt-in extension: legacy callers still use the original five fields and
// never receive the internal Search return status.
constexpr uint32_t FileDialogSearchEnabled=0x100;
enum FileDialogStatus : int { FileDialogCancel=0, FileDialogAccept=1, FileDialogClosed=2,
                              FileDialogPower=3, FileDialogSearch=4, FileDialogError=-1 };
constexpr int FileDialogWindowClosed=-1, FileDialogWindowError=-2;
struct FileDialogSearchState {char directory[MaxPath],name[MaxPath];uint32_t filtered,resume;};
struct FileDialogRequest {
    uint32_t mode;
    const char* directory;       // initial absolute folder, or nullptr
    const char* name;            // optional initial name
    const char* filterLabel;     // optional e.g. "Images"
    const char* extensions;      // optional ASCII list: "bmp;png;jpg;jpeg"
    FileDialogSearchState* search=nullptr; // accessed only with FileDialogSearchEnabled
};
struct FileDialogResult {
    char path[MaxPath];
    uint32_t replace;            // existing regular file, explicitly confirmed
};
struct FileDialogHost {
    void* context;
    int (*begin)(void*,GdiRect*); // acquire/clear drawing surface, return client area
    int (*present)(void*);
    int (*event)(void*,Pointer*); // K_* or FileDialogWindowClosed/Error
    uint32_t (*drives)();
    uint32_t (*list)(const char*,uint32_t,FileInfo*,uint32_t,ListResult*);
    uint32_t (*stat)(const char*,FileInfo*);
    uint32_t (*ticks)();
};
using FileDialogFn=int (*)(const FileDialogHost*,const FileDialogRequest*,FileDialogResult*);
}
