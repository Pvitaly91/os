#pragma once
#include "apps/file_open.hpp"
#include "apps/app_icons.hpp"
#include "apps/application_metadata.hpp"

namespace os::app::icons {
enum class FileIcon { Unknown, Drive, Folder, Text, Application, Library, Binary, Driver, Image, UsbDrive,
    FilesApp=16,EditorApp=16+EditorArt,SettingsApp=16+SettingsArt,DisplayApp=16+DisplayArt,
    MouseApp=16+MouseArt,KeyboardApp=16+KeyboardArt,InfoApp=16+InfoArt,OtherApp=16+OtherArt,
    TasksApp=16+TasksArt,AssociationApp=16+AssociationArt,PhotoApp=16+PhotoArt,DevicesApp=16+DevicesArt,PowerApp=16+PowerArt };
using AssociationResolver=bool (*)(const char*,Path&);
inline FileIcon applicationIcon(const Path& path,const Storage* fs=nullptr){
    const int i=index(file_open::installed(path));
    if(i>=0)return FileIcon(int(FileIcon::FilesApp)+i);
    module::PortableMetadata meta{};if(fs && readApplicationMetadata(*fs,path,meta) && meta.art>=0)return FileIcon(int(FileIcon::FilesApp)+meta.art);
    return FileIcon::Application;
}
inline FileIcon typeIcon(const Entry& e,const Path& path,AssociationResolver resolve=nullptr,const Storage* fs=nullptr) {
    if(e.directory)return FileIcon::Folder;
    if(file_open::executable(e.name))return applicationIcon(path,fs);
    if(file_open::extension(e.name,".LIB"))return FileIcon::Library;
    if(file_open::extension(e.name,".DRV"))return FileIcon::Driver;
    if(file_open::extension(e.name,".LNK"))return FileIcon::Unknown;
    Path program;
    if(resolve&&resolve(e.name,program))return applicationIcon(program,fs);
    if(file_open::text(e.name))return FileIcon::Text;
    if(file_open::image(e.name))return FileIcon::Image;
    if(file_open::extension(e.name,".BIN") || file_open::extension(e.name,".DAT") || file_open::extension(e.name,".OBJ") || file_open::extension(e.name,".IMG"))return FileIcon::Binary;
    return FileIcon::Unknown;
}
}
