#pragma once
#include "core/program.hpp"
#include "core/file_dialog.hpp"
#include "core/context_menu.hpp"
namespace os::app {
void runDocument(ProgramMain);
int chooseFileDialog(GuiWindow&,const user::FileDialogRequest&,user::FileDialogResult&);
const menu::Api* contextMenuApi();
// Valid for the current full GuiBegin/GuiPresent paint. Paint this rectangle
// with GDI first so its damage is included in the commit.
uint32_t* documentPixels(const GuiWindow&,GdiRect,uint32_t& stride);
uint32_t executeFile(module::Id);
uint32_t executePath(const Path&,const Path&);
uint32_t startDocumentWindowResult();
bool commitSystemPreferences();
Error documentVersion(const Path&,FileVersion&);
Error documentReadVersion(const Path&,void*,size_t,size_t&,FileVersion&);
Error documentSaveVersion(const Path&,const void*,size_t,const FileVersion*,FileVersion&,Error*);
Error documentSameFile(const Path&,const Path&,bool&);
bool bindDocument(const Path&,bool readOnly);
void runSystem(ProgramMain,module::Id);
}
