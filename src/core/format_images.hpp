#pragma once

namespace os::format {
// Shared by the user-mode handlers and the Photo chooser. Browsing a
// directory only inspects names and never loads the registered handlers.
#define OS_IMAGE_FORMAT(id,library,signature,list) inline constexpr char id##Extensions[]=list;
#include "format_images.def"
#undef OS_IMAGE_FORMAT
inline constexpr char ImageList[]=
#define OS_IMAGE_FORMAT(id,library,signature,list) ";" list
#include "format_images.def"
#undef OS_IMAGE_FORMAT
    ;
inline constexpr const char* ImageExtensions=ImageList+1;
static_assert(sizeof(ImageList)-1<=96,"Image extensions must fit app metadata and file dialogs");
}
