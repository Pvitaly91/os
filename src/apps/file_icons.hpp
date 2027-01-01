#pragma once
#include "apps/desktop_items.hpp"
#include "apps/association_api.hpp"
#include "apps/file_icon_kind.hpp"

namespace os::app::icons {
inline bool isShortcut(const Entry& e){return !e.directory && desktop::shortcut(e.name);}
inline FileIcon fileIcon(const Storage& fs,const Path& folder,const Entry& e,AssociationResolver resolve=associations::resolve) {
    Path path;if(folder.child(e.name,path)!=Error::ok)return FileIcon::Unknown;
    if(!isShortcut(e))return typeIcon(e,path,resolve,&fs);
    Path target;Entry info{};
    // Icon metadata never grants permission to execute. A broken or nested
    // shortcut falls back to the generic icon with the shortcut arrow.
    if(desktop::readTarget<PathCapacity+sizeof(desktop::LinkHeader)>(fs,path,target)!=Error::ok ||
       !fs.stat || fs.stat(target,info)!=Error::ok || isShortcut(info))return FileIcon::Unknown;
    return typeIcon(info,target,resolve,&fs);
}
inline void scanGraphic(const Storage& fs,desktop::Items& items,unsigned page,AssociationResolver resolve=associations::resolve) {
    desktop::scan(fs,items,page);
    if(items.error!=Error::ok)return;
    Path folder;Path::parse(desktop::Folder,folder);
    for(unsigned i=0;i<page && items.top+i<items.count;++i){
        auto& item=items.rows[i];Entry e{};memcpy(e.name,item.name,strlen(item.name)+1);e.directory=item.directory;
        item.icon=fileIcon(fs,folder,e,resolve);
    }
}
// A common icon renderer for file lists and the desktop at native sizes.
inline void drawFileIcon(void (*fill)(int,int,int,int,unsigned),int x,int y,FileIcon kind,int size,bool link=false) {
    auto f=[&](int a,int b,int w,int h,unsigned c){int xx=a*size/16,yy=b*size/16;const int ww=(a+w)*size/16-xx,hh=(b+h)*size/16-yy;if(ww>0&&hh>0)fill(x+xx,y+yy,ww,hh,c);};
    if(theme::decor && (size==22 || size==44)){
        const int id=kind==FileIcon::Drive?UIFX_DRIVE:kind==FileIcon::Folder?UIFX_FOLDER:
            kind==FileIcon::Image?UIFX_PHOTO:kind==FileIcon::Unknown || kind==FileIcon::Text?UIFX_FILE:-1;
        const unsigned ink=kind==FileIcon::Folder?0xe49b2b:kind==FileIcon::Image?0x378b79:
            kind==FileIcon::Drive?unsigned(theme::TextMuted):0x527bab;
        if(id>=0 && theme::decor->icon(x,y,unsigned(id),size,ink)){
            if(link)icons::art(fill,x,y,icons::ShortcutArt,size);
            return;
        }
    }
    switch(kind) {
    case FileIcon::FilesApp: case FileIcon::EditorApp: case FileIcon::SettingsApp:
    case FileIcon::DisplayApp: case FileIcon::MouseApp: case FileIcon::KeyboardApp:
    case FileIcon::InfoApp: case FileIcon::OtherApp: case FileIcon::TasksApp: case FileIcon::AssociationApp: case FileIcon::PhotoApp: case FileIcon::DevicesApp: case FileIcon::PowerApp:
        icons::art(fill,x,y,int(kind)-int(FileIcon::FilesApp),size);break;
    case FileIcon::UsbDrive:
        // USB-A plug, teal body, status LED: distinct silhouette from fixed disk.
        f(10,5,6,6,0x879eab);f(11,6,4,4,0xd8e6ec);f(12,6,1,1,0x536b7b);f(14,6,1,1,0x536b7b);
        f(0,3,11,10,0x20556b);f(1,4,9,8,0x368b91);f(2,4,8,2,0x73c7c6);f(2,9,2,2,0xb3f2b9);break;
    case FileIcon::Drive:
        f(0,2,16,11,0x54778c);f(1,10,14,3,0x233d50);f(11,10,3,2,0x79e4b3);break;
    case FileIcon::Folder:
        if(size>=28){icons::art(fill,x,y,icons::FilesArt,size);break;}
        f(0,2,7,4,0xd28a32);f(0,4,16,10,0xe6aa45);f(1,6,14,7,0xffce6a);break;
    case FileIcon::Application:
        icons::application(fill,x,y,module::Id::External,size);break;
    case FileIcon::Library:
        f(1,2,5,12,0x7857a8);f(7,1,5,13,0x4f76bb);f(12,3,3,11,0x9a72c9);
        f(2,4,3,2,0xded2f4);f(8,3,3,2,0xe3e9ff);f(2,11,3,1,0xc5ace5);break;
    case FileIcon::Binary:
        f(1,1,14,13,0x2e4658);f(2,2,12,11,0x45627a);
        for(int i=0;i<2;++i){int yy=4+i*5;f(4,yy,3,4,0xa7dece);f(5,yy+1,1,2,0x45627a);f(10,yy,1,4,0xa7dece);}
        break;
    case FileIcon::Driver:
        f(3,3,10,10,0x245a55);f(5,5,6,6,0x55a78d);
        for(int i=0;i<3;++i){f(4+3*i,1,1,2,0x637f8f);f(4+3*i,13,1,2,0x637f8f);f(1,4+3*i,2,1,0x637f8f);f(13,4+3*i,2,1,0x637f8f);}break;
    case FileIcon::Image:
        f(1,1,15,14,0x436881);f(2,2,13,12,0x96cde6);
        f(11,3,3,3,0xffd778);f(3,9,5,5,0x4a9a66);f(7,7,4,7,0x347955);f(11,10,4,4,0x5ca26a);break;
    default:
        // Blank folded sheet for an unknown format; only text has writing.
        f(3,0,8,15,0xa5b8c8);f(11,3,3,12,0xa5b8c8);f(4,1,6,13,0xffffff);f(10,4,3,10,0xffffff);f(10,1,1,3,0xc1d0df);f(11,3,2,1,0xc1d0df);
        if(kind==FileIcon::Text){f(6,5,5,1,0x8297a9);f(6,8,5,1,0x8297a9);f(6,11,4,1,0x8297a9);}
        break;
    }
    if(link)icons::art(fill,x,y,icons::ShortcutArt,size);
}
}
