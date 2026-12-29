#pragma once
#include "apps/fileops_api.hpp"
#include "core/context_menu.hpp"

// The menu library does not read or write documents. These optional Ring 3
// helpers bind the standard commands to existing clipboard and file APIs.
namespace os::menu {
struct ClipboardCommands {
    clipboard::Snapshot snapshot{};
    Item copy{},cut{},paste{};
    uint32_t refresh(clipboard::Api& api,uint32_t format,bool canCopy,bool canCut,bool canPaste,
                     uint32_t parent=Root){
        snapshot={};
        const auto rc=clipboard::validApi(api)?api.query(&snapshot):user::Unavailable;
        const bool available=rc==user::Ok && snapshot.service && clipboard::validInfo(snapshot.info);
        copy=standard(Copy,available && canCopy,parent);
        cut=standard(Cut,available && canCut,parent);
        paste=standard(Paste,available && canPaste && snapshot.info.format==format,parent);
        return available?user::Ok:rc==user::Ok?user::Invalid:rc;
    }
};
// Standard extension provider. History rows address generations, not mutable
// indices, and selection restores data without executing a filesystem action.
struct ClipboardHistoryMenu {
    static constexpr uint32_t ClearCommand=Custom+0x300,FirstCommand=ClearCommand+1;
    clipboard::HistoryCatalog catalog{};
    clipboard::Snapshot current{};
    char labels[clipboard::HistoryLimit][64]{};
    bool handles(uint32_t command)const{return command==ClearCommand||(command>=FirstCommand&&command<FirstCommand+clipboard::HistoryLimit);}
    void append(clipboard::Api& api,Item* items,unsigned capacity,unsigned& n,uint32_t format=clipboard::None,unsigned reserve=0){
        catalog={};current={};if(!clipboard::validApi(api)||api.historyList(&catalog,&current)!=user::Ok||!catalog.count||capacity<n+2+reserve)return;
        Item section[clipboard::HistoryLimit+2]{};unsigned used=1;section[0]=submenu(Root,"Clipboard history");
        for(unsigned i=0;i<catalog.count&&used+1<capacity-n-reserve;++i){const auto& row=catalog.rows[i];auto* label=labels[i];unsigned at=0;
            const char* name=clipboard::formatName(row.info.format);while(*name&&at+1<sizeof labels[i])label[at++]=*name++;
            if(row.preview[0]&&at+3<sizeof labels[i]){label[at++]=':';label[at++]=' ';for(unsigned j=0;row.preview[j]&&at+1<sizeof labels[i];++j)label[at++]=row.preview[j];}label[at]=0;
            section[used++]={FirstCommand+i,0,format&&row.info.format!=format?uint32_t(Disabled):0u,CopyIcon,label,nullptr};
        }
        section[used++]={ClearCommand,0,0,DeleteIcon,"Clear history",nullptr};appendSection(items,capacity,n,section,used);
    }
    uint32_t execute(clipboard::Api& api,uint32_t command,clipboard::Snapshot* out=nullptr){
        if(!clipboard::validApi(api)||!current.service||!handles(command))return user::BadArgument;
        if(command==ClearCommand)return api.historyClear(&current,out);
        const unsigned i=command-FirstCommand;if(i>=catalog.count)return user::BadArgument;
        return api.historyRestore(&current,catalog.rows[i].info.generation,out);
    }
};
inline uint32_t copyText(clipboard::Api& api,const char* text,uint32_t bytes,clipboard::Snapshot* out=nullptr){
    return clipboard::validApi(api)?api.setText(text,bytes,nullptr,out):user::Unavailable;
}
inline uint32_t pasteText(clipboard::Api& api,const clipboard::Snapshot& expected,char* text,uint32_t capacity){
    if(!clipboard::validApi(api))return user::Unavailable;
    if(expected.info.format!=clipboard::Utf8)return user::BadArgument;
    return api.readText(&expected,text,capacity,nullptr);
}
inline uint32_t selectFiles(clipboard::Api& api,uint32_t command,const char* const* paths,
                            uint32_t count,clipboard::Snapshot* out=nullptr){
    if(!clipboard::validApi(api))return user::Unavailable;
    if(command!=Copy && command!=Cut)return user::BadArgument;
    return api.setPaths(paths,count,command==Cut?clipboard::Cut:clipboard::Copy,nullptr,out);
}
inline uint32_t pasteFiles(fileops::Client& client,clipboard::Api& api,const clipboard::Snapshot& expected,
                           const char* directory,fileops::Handle* handles,uint32_t capacity,uint32_t& accepted){
    accepted=0;
    if(!clipboard::validApi(api))return user::Unavailable;
    if(expected.info.format!=clipboard::Paths)return user::BadArgument;
    const auto rc=client.open();
    // Do not clear a Cut snapshot here: only the job owner/UI can decide
    // when all moves completed, using the original clipboard generation.
    return rc==user::Ok?client.submitClipboard(api,expected,directory,handles,capacity,accepted):rc;
}
}
