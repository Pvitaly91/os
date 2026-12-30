#pragma once
#include "apps/context_menu_api.hpp"
#include "core/api_error.hpp"
#include "apps/file_open.hpp"
#include "apps/file_selection.hpp"
#include "apps/recycle_api.hpp"
#include "apps/drag_drop_api.hpp"

namespace os::app {
inline constexpr auto& TransferNotice=fileops::TransferNotice;
inline uint32_t openTransferManager(){
    const auto pid=user::ipcFind(fileops::TransferUiEndpoint);
    if(pid && pid<0x80000000u)return user::Ok; // existing window stays in taskbar
    return user::invoke(user::Call::DocExecute,uint32_t(module::Id::TransferManager));
}
inline uint32_t openRecycleBin(){
    const auto pid=user::ipcFind(recycle::Endpoint);if(pid && pid<0x80000000u)return user::Ok;
    return user::invoke(user::Call::DocExecute,uint32_t(module::Id::RecycleBin));
}
// Shared by the file browser and graphical shell. It owns only the local
// menu and status handles; the service owns transfers and Cut finalization.
class FileClipboardUi {
    clipboard::Api clip{};
    fileops::Client jobs;
    menu::ClipboardCommands commands{};
    menu::ClipboardHistoryMenu clipHistory{};
    fileops::Handle first{};
    uint32_t count{};
    bool needsManager{},offeredManager{},deleting{},undoing{},redoing{};
    uint64_t shownDone=~uint64_t(0),shownTotal=~uint64_t(0);
    uint32_t shownFlags=~0u,shownState=~0u;
    char progress[96]{};
    static char* number(char* p,uint64_t n){
        char digits[21];unsigned k=0;do{const auto q=n/10;digits[k++]=char('0'+unsigned(n-q*10));n=q;}while(n);
        while(k)*p++=digits[--k];*p=0;return p;
    }
public:
    static constexpr uint32_t KeepBothCommand=menu::Custom+20,TransfersCommand=menu::Custom+21,RenameCommand=menu::Custom+22,EraseCommand=menu::Custom+23,BinCommand=menu::Custom+24,UndoCommand=menu::Custom+25,RedoCommand=menu::Custom+26,CopyPathCommand=menu::Custom+27;
    menu::State popup{};
    Path target,completedTarget,pendingTarget;
    // Passive toolbar/menu refresh must not start a service (or load a
    // library) merely to learn that the session clipboard is still empty.
    // The first explicit Copy/Cut/Copy path operation starts it on demand.
    static bool clipboardRunning(){
        const auto pid=user::ipcFind(clipboard::Endpoint);
        return pid && pid<0x80000000u;
    }
    uint32_t refresh(bool copy,bool cut,bool paste){
        if(!clipboardRunning()){
            commands={};commands.copy=menu::standard(menu::Copy,copy);
            commands.cut=menu::standard(menu::Cut,cut);
            commands.paste=menu::standard(menu::Paste,false);
            return user::Ok;
        }
        auto rc=clipboard::validApi(clip)?user::Ok:user::openClipboard(clip);
        if(rc==user::Ok)rc=commands.refresh(clip,clipboard::Paths,copy,cut,paste);
        else {commands={};commands.copy=menu::standard(menu::Copy,false);commands.cut=menu::standard(menu::Cut,false);commands.paste=menu::standard(menu::Paste,false);}
        return rc;
    }
    const menu::ClipboardCommands& items()const{return commands;}
    bool canPaste()const{return !(commands.paste.flags&menu::Disabled);}
    void appendHistory(menu::Item* items,unsigned capacity,unsigned& n,unsigned reserve=0){if(clipboardRunning())clipHistory.append(clip,items,capacity,n,clipboard::Paths,reserve);}
    bool historyCommand(uint32_t cmd)const{return clipHistory.handles(cmd);}
    uint32_t clipboardHistory(uint32_t cmd){const auto rc=clipHistory.execute(clip,cmd);if(rc==user::Ok)user::log(cmd==menu::ClipboardHistoryMenu::ClearCommand?"CLIP HISTORY CLEAR\r\n":"CLIP HISTORY RESTORE\r\n");return rc;}
    static const char* clipboardHistoryMessage(uint32_t cmd,uint32_t rc){return rc!=user::Ok?error(rc):cmd==menu::ClipboardHistoryMenu::ClearCommand?"Clipboard history cleared":"Clipboard restored - use Paste";}
    static menu::Item copyPathItem(bool enabled){return {CopyPathCommand,menu::Root,enabled?0u:uint32_t(menu::Disabled),menu::CopyIcon,"Copy path",nullptr};}
    uint32_t copyPath(const Path& path){if(!path.drive())return user::BadArgument;auto rc=clipboard::validApi(clip)?user::Ok:user::openClipboard(clip);return rc==user::Ok?menu::copyText(clip,path.text(),uint32_t(strlen(path.text()))):rc;}
    menu::Item keepBothItem()const{return {KeepBothCommand,menu::Root,canPaste()?0u:uint32_t(menu::Disabled),menu::PasteIcon,"Paste (keep both)",nullptr};}
    menu::Item transfersItem()const{return {TransfersCommand,menu::Root,0,menu::NoIcon,"File transfers","T"};}
    menu::Item binItem()const{return {BinCommand,menu::Root,0,menu::NoIcon,"Recycle bin","B"};}
    menu::Item historyItem(bool redo){fileops::Status s{};const bool enabled=jobs.open()==user::Ok && jobs.historyInfo(s)==user::Ok && !(s.flags&fileops::HistoryBusy) && (redo?s.total:s.done);
        return {redo?RedoCommand:UndoCommand,menu::Root,enabled?0u:uint32_t(menu::Disabled),menu::NoIcon,redo?"Redo":"Undo",redo?"Ctrl+Y":"Ctrl+Z"};}
    uint32_t history(bool redo){
        auto rc=jobs.open();fileops::Handle h{};if(rc==user::Ok)rc=jobs.history(redo,h);
        if(rc==user::Ok){first=h;count=1;deleting=false;undoing=!redo;redoing=redo;pendingTarget={};completedTarget={};shownDone=shownTotal=~uint64_t(0);shownFlags=shownState=~0u;needsManager=offeredManager=false;}
        return rc;
    }
    static const char* historyMessage(uint32_t rc,bool redo){
        if(rc==user::Ok)return redo?"Redo queued":"Undo queued";
        if(rc==user::Empty)return redo?"Nothing to redo":"Nothing to undo";
        if(rc==uint32_t(Error::conflict) || rc==uint32_t(Error::exists))return "Cannot undo/redo: filesystem changed or destination occupied";
        if(rc==user::Busy)return "Wait for active file operations to finish";
        return error(rc);
    }
    static menu::Item renameItem(bool enabled){return {RenameCommand,menu::Root,enabled?0u:uint32_t(menu::Disabled),menu::NoIcon,"Rename","F2"};}
    static menu::Item eraseItem(bool enabled){return {EraseCommand,menu::Root,enabled?0u:uint32_t(menu::Disabled),menu::NoIcon,"Delete permanently","Shift+Del"};}
    uint32_t remove(const FileSelection& selection,const Path& path,bool permanent){
        unsigned n=selection.active?selection.count():path.drive()?1u:0u;if(!n)return user::BadArgument;
        auto* a=static_cast<const char**>(user::allocate(n*sizeof(const char*)));if(!a)return user::OutOfMemory;
        for(unsigned i=0;i<n;++i)a[i]=selection.active?selection.at(i):path.text();
        auto rc=jobs.open();fileops::Handle h{};
        if(rc==user::Ok)rc=jobs.removeGroup(a,n,permanent,h);user::release(a);
        if(rc==user::Ok){first=h;count=n;deleting=true;undoing=redoing=false;pendingTarget={};completedTarget={};shownDone=shownTotal=~uint64_t(0);shownFlags=shownState=~0u;needsManager=offeredManager=false;}
        return rc;
    }
    uint32_t rename(const Path& from,const char* name){
        if(!name || !*name || strchr(name,'\\') || strchr(name,'/') || !strcmp(name,".") || !strcmp(name,".."))return user::BadArgument;
        Path parent,to;if(from.child("..",parent)!=Error::ok || parent.child(name,to)!=Error::ok)return user::BadArgument;
        auto rc=jobs.open();fileops::Handle h{};if(rc==user::Ok)rc=jobs.mutate(fileops::RenameItem,from.text(),to.text(),h);
        return rc;
    }
    uint32_t drop(const Path& directory){
        drag::Drop d;auto rc=d.receive();if(rc!=user::Ok)return rc;
        if(!directory.drive() || systemPath(directory) || recyclePath(directory))return user::BadArgument;
        rc=jobs.open();if(rc!=user::Ok)return rc;
        fileops::Handle h{};uint32_t flags=0;rc=jobs.drop(d.paths(),d.info.bytes,d.info.items,d.info.effect,d.info.revision,directory.text(),h,flags);
        if(rc==user::Ok){first=h;count=d.info.items;deleting=undoing=redoing=false;pendingTarget={};completedTarget={};shownDone=shownTotal=~uint64_t(0);shownFlags=shownState=~0u;needsManager=offeredManager=false;if(flags&fileops::ConflictHint)offerManager();}
        return rc;
    }
    bool busy()const{return count!=0;}
    bool managerRequested()const{return needsManager;}
    void offerManager(){if(offeredManager)return;offeredManager=true;needsManager=openTransferManager()!=user::Ok;}
    static bool canCut(const Path& p,const Entry& e){return !e.readOnly && !e.hidden && !e.system && !systemPath(p) && !recyclePath(p);}
    static const char* error(uint32_t rc){
        if(rc==clipboard::Stale)return "Clipboard changed; reopen the menu";
        if(rc==user::BadArgument)return "Invalid destination or folder inside itself";
        if(rc==uint32_t(Error::exists))return "Name exists. Right-click: Paste (keep both)";
        if(rc<=uint32_t(Error::outOfMemory))return message(Error(rc));
        return user::apiError(rc);
    }
    uint32_t select(const Storage& fs,const Path& path,uint32_t command){
        Entry e{};if(!path.drive() || path.root())return user::BadArgument;
        const auto rc=fs.stat(path,e);if(rc!=Error::ok)return uint32_t(rc);
        if(command==menu::Cut && !canCut(path,e))return user::Denied;
        if(!clipboard::validApi(clip)){auto r=user::openClipboard(clip);if(r!=user::Ok)return r;}
        const char* files[]={path.text()};return menu::selectFiles(clip,command,files,1);
    }
    uint32_t select(const Storage& fs,const FileSelection& selection,uint32_t command){
        const unsigned n=selection.count();
        if(!n)return user::BadArgument;
        // Preflight every member before publishing a new clipboard generation.
        for(unsigned i=0;i<n;++i){
            Path p;Entry e{};auto rc=Path::parse(selection.at(i),p);
            if(rc==Error::ok)rc=fs.stat(p,e);
            if(rc!=Error::ok)return uint32_t(rc);
            if(command==menu::Cut && !canCut(p,e))return user::Denied;
        }
        auto* paths=static_cast<const char**>(user::allocate(n*sizeof(const char*)));
        if(!paths)return user::OutOfMemory;
        for(unsigned i=0;i<n;++i)paths[i]=selection.at(i);
        auto rc=clipboard::validApi(clip)?user::Ok:user::openClipboard(clip);
        if(rc==user::Ok)rc=menu::selectFiles(clip,command,paths,n);
        user::release(paths);return rc;
    }
    uint32_t paste(const Path& destination,bool keepBoth=false){
        if(!destination.drive() || systemPath(destination) || recyclePath(destination) || !canPaste())return user::BadArgument;
        Path selected;
        if(!keepBoth && commands.snapshot.info.items==1 && commands.snapshot.info.bytes<=PathCapacity){
            char path[PathCapacity]{};Path from;
            if(clip.readPaths(&commands.snapshot,path,sizeof path,nullptr)==user::Ok && Path::parse(path,from)==Error::ok)
                destination.child(from.name(),selected);
        }
        auto rc=jobs.open();if(rc!=user::Ok)return rc;
        fileops::Handle h{};uint32_t n=0,flags=0;rc=jobs.paste(commands.snapshot,destination.text(),h,n,keepBoth,true,&flags);
        if(rc==user::Ok){first=h;count=n;deleting=false;undoing=redoing=false;pendingTarget=selected;completedTarget={};shownDone=shownTotal=~uint64_t(0);shownFlags=shownState=~0u;needsManager=offeredManager=false;if(flags&fileops::ConflictHint)offerManager();}return rc;
    }
    // Called on regular UI events and filesystem refreshes, not a busy loop.
    // Jobs from a closed UI remain owned by the system service.
    const char* poll(){
        if(!count)return nullptr;
        fileops::Status s{};const auto rc=jobs.batch(first,s);
        if(rc!=user::Ok){count=0;return "Transfer status unavailable";}
        if(!fileops::terminal(s.state)){
            if(s.state==fileops::Conflict){offerManager();if(shownState==s.state)return nullptr;shownState=s.state;return "Conflict: open File transfers (T)";}
            if(s.done==shownDone && s.total==shownTotal && s.flags==shownFlags)return nullptr;
            shownDone=s.done;shownTotal=s.total;shownFlags=s.flags;shownState=s.state;
            if(s.flags&fileops::Planning)return "Calculating folder size...";
            memcpy(progress,"Transferring ",13);auto* p=number(progress+13,s.done/1024);
            memcpy(p," / ",3);p=number(p+3,s.total/1024);memcpy(p," KiB",5);return progress;
        }
        const bool success=s.state==fileops::Complete;
        jobs.batch(first,s,true);
        count=0;if(success)completedTarget=pendingTarget;pendingTarget={};
        if(undoing || redoing){const bool redo=redoing;undoing=redoing=false;return success?(redo?"Redo complete":"Undo complete"):"Undo/Redo failed; see File transfers (T)";}
        return deleting?(success?"Delete operation complete":"Delete incomplete; see File transfers (T)"):(success?"File transfer complete":"Transfer incomplete; check source and destination");
    }
};
}
