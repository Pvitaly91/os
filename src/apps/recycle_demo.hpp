#pragma once
#include "apps/fileops_demo.hpp"
#include "apps/recycle_api.hpp"
namespace os::recycle_demo {
using namespace user;
using namespace fileops;
inline bool missing(const Path& p){FileInfo f{};return tree::stat(p,f)==tree::missing;}
inline bool find(const Path& origin,Path& slot){
    Path root;recycle::root(origin.drive(),root);unsigned at=0;
    for(;;){
        FileInfo entries[MaxEntries];ListResult result{};const ListRequest r{address(root.text()),at,address(entries),MaxEntries,address(&result)};
        if(invoke(Call::FileList,address(&r))!=Ok)return false;
        for(unsigned i=0;i<result.count;++i){Path candidate,payload,found;
            if(root.child(entries[i].name,candidate)==Error::ok && recycle::entry(candidate,payload,found)==Ok && app::file_open::same(found.text(),origin.text())){slot=candidate;return true;}}
        if(result.next==Invalid)return false;at=result.next;
    }
}
inline bool run(){
    Path a,b,c,folder,sub,child,empty,gui,sa,sb,sc,protectedPath;
    Path::parse("C:\\R-OLD.TXT",a);Path::parse("C:\\R-NEW.TXT",b);Path::parse("D:\\R-EXFAT.TXT",c);
    Path::parse("C:\\R-TREE",folder);folder.child("SUB",sub);sub.child("DATA.TXT",child);folder.child("EMPTY",empty);
    Path::parse("C:\\R-GUI.TXT",gui);Path::parse("C:\\OS",protectedPath);
    if(!missing(a)||!missing(b)||!missing(c)||!missing(folder)||!missing(gui))return false;
    Client ops;Handle h{};Status s{};auto tiny=fileops_demo::tiny;
    if(!tiny(a,true)||!tiny(c,true)||tree::pathCall(Call::FileMkdir,folder)!=Ok||tree::pathCall(Call::FileMkdir,sub)!=Ok||
       tree::pathCall(Call::FileMkdir,empty)!=Ok||!tiny(child,true)||ops.open()!=Ok)return false;
    if(invoke(Call::FileMutation,0)!=Denied || ops.mutate(RenameItem,a.text(),b.text(),h)!=Ok ||
       !fileops_demo::wait(ops,h,Complete,s)||!missing(a)||!tiny(b,false))return false;
    log("RECYCLE RENAME PASS\r\n");
    const char* group[]={b.text(),folder.text(),c.text()};
    if(ops.removeGroup(group,3,false,h)!=Ok||!fileops_demo::waitBatch(ops,h,s)||!missing(b)||!missing(folder)||!missing(c)||
       !find(b,sb)||!find(folder,sa)||!find(c,sc))return false;
    log("RECYCLE GROUP PASS\r\n");
    if(!tiny(b,true)||ops.mutate(RestoreItem,sb.text(),"",h)!=uint32_t(Error::exists)||!tiny(b,false))return false;
    if(!fileops_demo::remove(b.text())||ops.mutate(RestoreItem,sb.text(),"",h)!=Ok||!fileops_demo::wait(ops,h,Complete,s)||!tiny(b,false)||!missing(sb))return false;
    if(ops.mutate(RestoreItem,sc.text(),"",h)!=Ok||!fileops_demo::wait(ops,h,Complete,s)||!tiny(c,false))return false;
    if(ops.mutate(RestoreItem,sa.text(),"",h)!=Ok||!fileops_demo::wait(ops,h,Complete,s)||!tiny(child,false))return false;
    log("RECYCLE RESTORE PASS\r\n");
    const char* bad[]={b.text(),protectedPath.text()};
    if(ops.removeGroup(bad,2,true,h)!=Denied||!tiny(b,false))return false;
    if(ops.removeGroup(group,3,true,h)!=Ok||!fileops_demo::waitBatch(ops,h,s)||!missing(b)||!missing(folder)||!missing(c))return false;
    log("RECYCLE PERMANENT PASS\r\n");
    if(!tiny(gui,true))return false;
    const char* one[]={gui.text()};if(ops.removeGroup(one,1,false,h)!=Ok||!fileops_demo::waitBatch(ops,h,s)||!missing(gui)||!find(gui,sa))return false;
    return true;
}
}
