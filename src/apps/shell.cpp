#include "apps/desktop.hpp"
#include "apps/desktop_scene.hpp"
#include "apps/double_click.hpp"
#ifdef OS_USER_DOCUMENT
#include "apps/file_clipboard_ui.hpp"
#include "apps/file_properties_api.hpp"
#include "core/file_search.hpp"
#include "apps/document_api.hpp"
#endif
#ifndef OS_USER_DOCUMENT
#include <chrono>
#endif

namespace {
using namespace os::app;
using namespace os::app::desktop;
uint32_t clickTicks(){
#ifdef OS_USER_DOCUMENT
    return os::user::ticks();
#else
    using namespace std::chrono;
    return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()/10);
#endif
}

bool controls(const Services& api,VideoMode mode,unsigned accent,const Items& list){
    Layout l(mode);
    const Display& d=*api.display;
    refreshLabels(d,l,accent,list);
    Bar bar{mode,list.cursor,accent,-1,-1};
    return api.panel(&api,bar)>=-1;
}
bool redraw(const Services& api,VideoMode mode,unsigned accent,const Items& list
#ifdef OS_USER_DOCUMENT
            ,const FileClipboardUi* clipboard=nullptr,const char* notice=nullptr
#endif
            ){
    Layout l(mode);scene(*api.display,l,accent,list);
#ifdef OS_USER_DOCUMENT
    if(notice && *notice){api.display->fill(8,l.barY-20,l.width-16,19,0x11213b);api.gdi->label(12,l.barY-18,l.width-24,0xffffff,notice);}
    if(clipboard && clipboard->popup.depth)if(const auto* widgets=contextMenuApi();os::menu::valid(widgets))widgets->draw(&clipboard->popup);
#endif
    Bar bar{mode,list.cursor,accent,-1,-1};
    return api.panel(&api,bar)>=-1;
}
}
#ifdef OS_USER_DOCUMENT
#include "apps/document_api.hpp"
static os::app::Action systemMain(const os::app::Services* api,os::app::Session& session) {
#else
extern "C" os::app::Action app_main(const os::app::Services* api,os::app::Session& session) {
#endif
    using namespace os::app;
    using namespace os::app::desktop;
    if (!accepts(api) || !api->display || !api->panel || !session.mode.width) return Action::Rejected;
    const auto& d=*api->display;
    const auto mode=session.mode;
    Layout l(mode);
    const auto& prefs=session.prefs;
    Items items{};const unsigned page=pageSize(l);
    os::app::icons::scanGraphic(api->fs,items,page);
    if(!redraw(*api,mode,prefs.accent,items))return Action::Rejected;
    char name[32];
    describe(mode,name);
    api->log("SHELL "); api->log(name); api->log(" TASKBAR\r\n");
    bool moved=false;
    DoubleClick clicks;
#ifdef OS_USER_DOCUMENT
    FileClipboardUi clipboard;
    FileSelection selection;
    const char* notice=nullptr;
    constexpr uint32_t MenuFolder=os::menu::Custom,MenuRefresh=os::menu::Custom+1,MenuSearch=os::menu::Custom+4;
    os::Path directory;os::Path::parse(Folder,directory);
    auto currentPath=[&](){os::Path p;if(items.count && items.error==os::Error::ok && items.cursor>=items.top && items.cursor-items.top<page)itemPath(items.rows[items.cursor-items.top].name,p);return p;};
    auto selectedCount=[&](){return selection.active?selection.count():items.count?1u:0u;};
    auto paint=[&](){
        items.explicitSelection=selection.active;items.selectionMask=0;
        if(selection.active)for(unsigned i=0;i<page && items.top+i<items.count;++i){os::Path p;if(itemPath(items.rows[i].name,p)==os::Error::ok && selection.contains(p))items.selectionMask|=1u<<i;}
        return redraw(*api,mode,prefs.accent,items,&clipboard,notice);
    };
    auto copyItems=[&](uint32_t cmd,const os::Path& path){
        const auto rc=selection.active?clipboard.select(api->fs,selection,cmd):clipboard.select(api->fs,path,cmd);
        notice=rc==os::user::Ok?(cmd==os::menu::Cut?"Cut to clipboard":"Copied to clipboard"):FileClipboardUi::error(rc);
        api->log(rc==os::user::Ok?(cmd==os::menu::Cut?"DESKTOP CUT\r\n":"DESKTOP COPY\r\n"):"DESKTOP CLIPBOARD ERROR\r\n");
    };
    auto pasteItems=[&](bool keepBoth=false){
        const auto rc=clipboard.paste(directory,keepBoth);notice=rc==os::user::Ok?"File transfer queued":FileClipboardUi::error(rc);
        api->log(rc==os::user::Ok?"DESKTOP PASTE QUEUED\r\n":"DESKTOP PASTE BLOCKED\r\n");
    };
    auto scan=[&](){os::app::icons::scanGraphic(api->fs,items,page);};
    // The foreground shell owns its desktop surface, not a document window.
    // Draw a lightweight confirmation/edit prompt on that surface.
    auto prompt=[&](bool rename,bool permanent,char* name,unsigned cap){
        const int w=l.width<530?l.width-20:510,h=132,x=(l.width-w)/2,y=(l.barY-h)/2;
        unsigned n=name?unsigned(strlen(name)):0;
        for(;;){
            d.fill(x,y,w,h,0xe4edf3);d.fill(x,y,w,23,0x20364a);
            api->gdi->label(x+8,y+4,w-16,0xffffff,rename?"Rename":permanent?"Permanent deletion":"Move to Recycle bin");
            api->gdi->label(x+10,y+33,w-20,0x20364a,rename?"New name":permanent?"Permanently delete selected items?":"Move selected items to Recycle bin?");
            if(rename){d.fill(x+10,y+54,w-20,23,0xffffff);api->gdi->label(x+14,y+58,w-28,0x20364a,name);}
            d.fill(x+10,y+93,w/2-14,25,0xb8dbe2);d.fill(x+w/2+4,y+93,w/2-14,25,0xd6e0e8);
            api->gdi->label(x+18,y+98,w/2-30,0x20364a,rename?"Rename (Enter)":"Confirm (Enter)");
            api->gdi->label(x+w/2+12,y+98,w/2-30,0x20364a,"Cancel (Esc)");
            os::app::Bar bar{mode,items.cursor,prefs.accent,-1,-1};api->panel(api,bar);
            Pointer pt{};const int k=api->event(&pt);
            if(k==K_ESC || k==K_WINDOW_REFRESH)return false;
            if(k==K_ENTER)return true;
            if(k==K_POINTER && (pt.pressed&1) && pt.y>=y+93 && pt.y<y+118 && pt.x>=x+10 && pt.x<x+w-10)return pt.x<x+w/2;
            if(rename && k==K_BACK && n){--n;while(n && (uint8_t(name[n])&0xc0)==0x80)--n;name[n]=0;}
            else if(rename && k>=32 && k<127 && n+1<cap){name[n++]=char(k);name[n]=0;}
        }
    };
    auto eraseItems=[&](bool permanent){if(!selectedCount()){notice="Select files or folders";return;}
        if(!prompt(false,permanent,nullptr,0)){notice="Cancelled";return;}
        auto rc=clipboard.remove(selection,currentPath(),permanent);notice=rc==os::user::Ok?"Delete operation queued":FileClipboardUi::error(rc);
        if(rc==os::user::Ok){selection.reset();api->log("DESKTOP DELETE QUEUED\r\n");}};
    auto renameItem=[&](){if(selectedCount()!=1){notice="Select one item";return;}
        os::Path path=currentPath();if(selection.active)os::Path::parse(selection.at(0),path);
        if(!path.drive())return;char name[os::NameCapacity]{};memcpy(name,path.name(),strlen(path.name())+1);
        if(!prompt(true,false,name,sizeof name)){notice="Cancelled";return;}
        const auto rc=clipboard.rename(path,name);notice=rc==os::user::Ok?"Rename queued":FileClipboardUi::error(rc);
        if(rc==os::user::Ok){selection.reset();api->log("DESKTOP RENAME QUEUED\r\n");}};
#endif
    for (;;) {
        Pointer p{};
        int k=api->event(&p);
        if(k==K_POINTER)clicks.observe(p);else clicks.reset();
#ifdef OS_USER_DOCUMENT
        if(const auto* widgets=contextMenuApi();os::menu::valid(widgets)){
            auto event=os::menu::documentEvent(k,&p);
            if(k==K_F5)event.kind=os::user::WinInputReset;
            const auto result=widgets->step(&clipboard.popup,&event);
            if(result.flags&os::menu::Chosen){
                clicks.reset();const auto command=result.command;
                if(command==os::menu::Copy || command==os::menu::Cut)copyItems(command,clipboard.target);
                else if(command==os::menu::Paste)pasteItems();
                else if(command==FileClipboardUi::KeepBothCommand)pasteItems(true);
                else if(clipboard.historyCommand(command))notice=FileClipboardUi::clipboardHistoryMessage(command,clipboard.clipboardHistory(command));
                else if(command==FileClipboardUi::CopyPathCommand){const auto rc=clipboard.copyPath(clipboard.target);notice=rc==os::user::Ok?"Path copied":FileClipboardUi::error(rc);}
                else if(command==os::menu::Delete)eraseItems(false);
                else if(command==FileClipboardUi::EraseCommand)eraseItems(true);
                else if(command==FileClipboardUi::RenameCommand)renameItem();
                else if(command==os::menu::Properties){const auto rc=os::user::invoke(os::user::Call::SystemProperties,os::user::address(clipboard.target.text()));if(rc==os::user::Ok){session.launchModule=os::module::Id::Dialog;paint();return Action::Files;}notice=FileClipboardUi::error(rc);}
                else if(command==FileClipboardUi::UndoCommand || command==FileClipboardUi::RedoCommand){const bool redo=command==FileClipboardUi::RedoCommand;notice=FileClipboardUi::historyMessage(clipboard.history(redo),redo);}
                else if(command==FileClipboardUi::BinCommand){session.launchModule=os::module::Id::RecycleBin;return Action::Files;}
                else if(command==FileClipboardUi::TransfersCommand){session.launchModule=os::module::Id::TransferManager;return Action::Files;}
                else if(command==MenuSearch){session.launchModule=os::module::Id::Search;return Action::Files;}
                else if(command==MenuRefresh){scan();notice=nullptr;}
                else if(command==os::menu::Open || command==MenuFolder){
                    const auto& path=command==MenuFolder?directory:clipboard.target;Action next{};
                    if(launchItem(api->fs,session,path,false,next)==os::Error::ok){paint();return next;}
                    notice="Cannot open item";
                }
                if(clipboard.managerRequested()){session.launchModule=os::module::Id::TransferManager;return Action::Files;}
                if(!paint())return Action::Rejected;continue;
            }
            if(result.flags&os::menu::Consumed){if(result.flags&os::menu::Redraw)if(!paint())return Action::Rejected;continue;}
            if(result.flags&os::menu::Redraw)if(!paint())return Action::Rejected;
            if(!clipboard.popup.depth && (k!=K_POINTER || p.pressed))if(const auto* done=clipboard.poll()){notice=done;if(clipboard.managerRequested()){session.launchModule=os::module::Id::TransferManager;return Action::Files;}if(!clipboard.busy())scan();if(!paint())return Action::Rejected;}
            if(k==K_POINTER && (p.pressed&2) && p.y<l.barY){
                clicks.reset();clipboard.target={};os::Entry entry{};bool hit=false;
                for(unsigned i=0;i<page && items.top+i<items.count;++i)if(itemRect(l,i).contains(p.x,p.y)){
                    items.cursor=items.top+i;
                    hit=itemPath(items.rows[i].name,clipboard.target)==os::Error::ok && api->fs.stat(clipboard.target,entry)==os::Error::ok;break;}
                if(hit && (!selection.active || !selection.contains(clipboard.target)))selection.reset();
                if(!hit)selection.reset(true);
                clipboard.refresh(hit,hit && (selectedCount()>1 || FileClipboardUi::canCut(clipboard.target,entry)),true);
                const auto& c=clipboard.items();auto copy=c.copy,cut=c.cut,paste=c.paste;
                if(!clipboard.canPaste())paste.flags|=os::menu::Disabled;
                os::menu::Item menu[os::menu::MaxItems]{};unsigned n=0;
                if(hit){menu[n++]=os::menu::standard(os::menu::Open,selectedCount()==1);menu[n++]=os::menu::separator();menu[n++]=copy;menu[n++]=cut;}
                menu[n++]=paste;menu[n++]=clipboard.keepBothItem();clipboard.appendHistory(menu,os::menu::MaxItems,n,12);if(hit)menu[n++]=clipboard.copyPathItem(selectedCount()==1);menu[n++]=os::menu::separator();
                menu[n++]={MenuFolder,os::menu::Root,0,os::menu::OpenIcon,"Open desktop folder",nullptr};
                menu[n++]={MenuRefresh,os::menu::Root,0,os::menu::NoIcon,"Refresh",nullptr};menu[n++]=clipboard.transfersItem();menu[n++]=clipboard.binItem();
                if(hit){menu[n++]=os::menu::standard(os::menu::Delete);menu[n++]=clipboard.eraseItem(true);menu[n++]=clipboard.renameItem(selectedCount()==1);menu[n++]=os::menu::standard(os::menu::Properties,selectedCount()==1);}
                if(!hit)menu[n++]={MenuSearch,os::menu::Root,0,os::menu::NoIcon,"Search files",nullptr};
                menu[n++]=clipboard.historyItem(false);menu[n++]=clipboard.historyItem(true);
                if(widgets->open(&clipboard.popup,{0,0,l.width,l.barY},p.x,p.y,menu,n)){
                    api->log("DESKTOP CONTEXT MENU OPEN\r\n");if(!paint())return Action::Rejected;continue;
                }
            }
        }
        if(k==K_DROP){
            os::Path target=directory;
            for(unsigned i=0;i<page && items.top+i<items.count;++i)if(items.rows[i].directory && itemRect(l,i).contains(p.x,p.y)){itemPath(items.rows[i].name,target);break;}
            const auto rc=clipboard.drop(target);notice=rc==os::user::Ok?"File drop queued":FileClipboardUi::error(rc);
            api->log(rc==os::user::Ok?"DESKTOP DROP QUEUED\r\n":"DESKTOP DROP FAILED\r\n");
            if(!paint())return Action::Rejected;continue;
        }
        if(k==K_SELECT_ALL){notice=selection.collect(api->fs,directory)?"All desktop items selected":"Cannot select all";if(!paint())return Action::Rejected;continue;}
        if(k==K_UNDO || k==K_REDO){const bool redo=k==K_REDO;notice=FileClipboardUi::historyMessage(clipboard.history(redo),redo);if(!paint())return Action::Rejected;continue;}
        if(k==K_COPY || k==K_CUT){if(selectedCount())copyItems(k==K_CUT?os::menu::Cut:os::menu::Copy,currentPath());else notice="Select files or folders";if(!paint())return Action::Rejected;continue;}
        if(k==K_DELETE || k==K_DELETE_PERMANENT){eraseItems(k==K_DELETE_PERMANENT);if(!paint())return Action::Rejected;continue;}
        if(k==K_F2){renameItem();if(!paint())return Action::Rejected;continue;}
        if(k=='b' || k=='B'){session.launchModule=os::module::Id::RecycleBin;return Action::Files;}
        if(k=='s' || k=='S'){session.launchModule=os::module::Id::Search;return Action::Files;}
        if(k=='t' || k=='T'){session.launchModule=os::module::Id::TransferManager;return Action::Files;}
        if(k==K_PASTE){clipboard.refresh(false,false,true);pasteItems();if(clipboard.managerRequested()){session.launchModule=os::module::Id::TransferManager;return Action::Files;}if(!paint())return Action::Rejected;continue;}
#endif
        if (k==K_ESC || k==K_F9) return Action::Text;
        if (k==K_F10) return Action::Shutdown;
        if (k==K_F8) return Action::Settings;
        if (k==K_F4) { session.launchModule=os::module::Id::Syscall; return Action::Launch; }
        if (k==K_F6 && d.count>1) {
            // F6 is a quick cycle through the established low-cost modes;
            // Settings exposes the complete hardware mode list.
            const unsigned quick=d.count<4?d.count:4;
            session.prefs.videoMode=prefs.videoMode>=quick?0:(prefs.videoMode+1)%quick;
            return Action::Shell;
        }
        if(k==K_F5){os::app::icons::scanGraphic(api->fs,items,page);
#ifdef OS_USER_DOCUMENT
            if(!paint())return Action::Rejected;
#else
            if(!redraw(*api,mode,prefs.accent,items))return Action::Rejected;
#endif
            continue;}
        if(k==K_F7){
            os::Path p;os::Path::parse(Folder,p);Action next{};
            if(launchItem(api->fs,session,p,false,next)==os::Error::ok)return next;
            continue;
        }
        unsigned old=items.cursor,oldTop=items.top;
#ifdef OS_USER_DOCUMENT
        const auto previous=currentPath();bool range=false;
        switch(k){case K_SELECT_LEFT:k=K_LEFT;range=true;break;case K_SELECT_RIGHT:k=K_RIGHT;range=true;break;
            case K_SELECT_UP:k=K_UP;range=true;break;case K_SELECT_DOWN:k=K_DOWN;range=true;break;
            case K_SELECT_HOME:k=K_HOME;range=true;break;case K_SELECT_END:k=K_END;range=true;break;}
#endif
        if(items.count){
            if(k==K_LEFT || k==K_UP)items.cursor=(items.cursor+items.count-1)%items.count;
            if(k==K_RIGHT || k==K_DOWN || k==K_TAB)items.cursor=(items.cursor+1)%items.count;
            if(k==K_HOME)items.cursor=0;
            if(k==K_END)items.cursor=items.count-1;
            if(k==K_PAGEDOWN)items.cursor=items.cursor+page<items.count?items.cursor+page:items.count-1;
            if(k==K_PAGEUP)items.cursor=items.cursor>=page?items.cursor-page:0;
            items.top=(items.cursor/page)*page;
            if(items.top!=oldTop)os::app::icons::scanGraphic(api->fs,items,page);
        }
#ifdef OS_USER_DOCUMENT
        if(range){notice=selection.range(api->fs,directory,currentPath(),previous)?nullptr:"Cannot extend selection";if(!paint())return Action::Rejected;continue;}
        if(k==K_LEFT || k==K_RIGHT || k==K_UP || k==K_DOWN || k==K_TAB || k==K_HOME || k==K_END){
            selection.reset();notice=nullptr;if(!paint())return Action::Rejected;continue;
        }
#endif
        if(k==K_POINTER && api->mouse){
            if(p.y>=l.barY){
                Bar bar{mode,0,prefs.accent,p.x,p.y};
                clicks.reset();
#ifdef OS_USER_DOCUMENT
                if((p.pressed&1)&&l.desktopButton().contains(p.x,p.y)){session.launchModule=os::module::Id::AppManager;return Action::Files;}
#endif
                if(p.pressed&1)api->panel(api,bar);
            } else if(p.pressed&1){
                bool hit=false;
                for(unsigned i=0;i<page && items.top+i<items.count;++i)if(itemRect(l,i).contains(p.x,p.y)){
                    hit=true;items.cursor=items.top+i;
#ifdef OS_USER_DOCUMENT
                    const auto target=currentPath();
                    os::drag::beginFiles(selection,target,p);
                    if(!(p.buttons&(PointerCtrl|PointerShift)) && selection.active && selection.count()>1 && selection.contains(target)){
                        clicks.reset();break;
                    }
                    if(p.buttons&(PointerCtrl|PointerShift)){
                        clicks.reset();const auto target=currentPath();notice=((p.buttons&PointerShift)?selection.range(api->fs,directory,target,previous):selection.toggle(target,previous))?nullptr:"Cannot extend selection";
                        break;
                    }
                    selection.reset();notice=nullptr;
#endif
                    if(clicks.press(items.cursor,p,clickTicks())){k=K_ENTER;api->log("DESKTOP DOUBLE CLICK\r\n");}
                    break;
                }
                if(!hit)clicks.reset();
#ifdef OS_USER_DOCUMENT
                if(!hit){selection.reset(true);notice=nullptr;}
                if(k==K_POINTER){if(!paint())return Action::Rejected;continue;}
#endif
            }
        }
        if(k==K_ENTER && items.count && items.error==os::Error::ok){
#ifdef OS_USER_DOCUMENT
            if(selection.active && (selectedCount()!=1 || !selection.contains(currentPath()))){notice="Select one item to open";if(!paint())return Action::Rejected;continue;}
#endif
            const auto& item=items.rows[items.cursor-items.top];os::Path p;Action next{};
            auto rc=itemPath(item.name,p);
            if(rc==os::Error::ok)rc=launchItem(api->fs,session,p,false,next);
            if(rc==os::Error::ok)return next;
            api->log("DESKTOP BLOCKED ");api->log(item.name);api->log("\r\n");
            d.fill(8,l.barY-16,l.width-16,15,0x11213b);d.text(8,l.barY-14,0xffffff,"Cannot open item");
        }
        if(oldTop!=items.top){
#ifdef OS_USER_DOCUMENT
            if(!paint())return Action::Rejected;
#else
            if(!redraw(*api,mode,prefs.accent,items))return Action::Rejected;
#endif
        }
        else if(old!=items.cursor && !controls(*api,mode,prefs.accent,items))return Action::Rejected;
        if (!moved && k==K_POINTER && (p.dx || p.dy)) {
            api->log("POINTER MOVED\r\n");
            moved=true;
        }
    }
}

#ifdef OS_USER_DOCUMENT
extern "C" void app_main(unsigned) {os::app::runSystem(systemMain,os::module::Id::Desktop);}
#endif
