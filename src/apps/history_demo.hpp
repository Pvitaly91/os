#pragma once
#include "apps/recycle_demo.hpp"
namespace os::history_demo {
using namespace user;
using namespace fileops;
inline bool replay(Client& ops,bool redo){Handle h{};Status s{};return ops.history(redo,h)==Ok && fileops_demo::waitBatch(ops,h,s) && ops.batch(h,s,true)==Ok;}
inline bool submit(Client& ops,const Path& a,const Path& b,uint32_t flags=0){Handle h{};Status s{};return ops.submit(a.text(),b.text(),flags,h)==Ok && fileops_demo::wait(ops,h,Complete,s);}
inline bool rename(Client& ops,const Path& a,const Path& b){Handle h{};Status s{};return ops.mutate(RenameItem,a.text(),b.text(),h)==Ok && fileops_demo::wait(ops,h,Complete,s);}
inline bool remove(Client& ops,const char* const* a,unsigned n,bool permanent){Handle h{};Status s{};return ops.removeGroup(a,n,permanent,h)==Ok && fileops_demo::waitBatch(ops,h,s);}
inline bool run(){
    Path a,b,m,r,dir,child,empty,dirCopy,childCopy,emptyCopy,other,conflict,overwrite,fixture;
    Path::parse("C:\\U-SRC.TXT",a);Path::parse("D:\\U-COPY.TXT",b);Path::parse("C:\\U-MOVE.TXT",m);Path::parse("C:\\U-REN.TXT",r);
    Path::parse("C:\\U-TREE",dir);dir.child("DATA.TXT",child);dir.child("EMPTY",empty);
    Path::parse("D:\\U-TREE",dirCopy);dirCopy.child("DATA.TXT",childCopy);dirCopy.child("EMPTY",emptyCopy);
    Path::parse("D:\\U-OTHER.TXT",other);Path::parse("D:\\U-CONFLICT.TXT",conflict);Path::parse("D:\\U-OVER.TXT",overwrite);Path::parse("C:\\U-GUI.TXT",fixture);
    auto tiny=fileops_demo::tiny;auto missing=recycle_demo::missing;auto isDir=fileops_demo::dirExists;
    const Path* fixtures[]={&a,&b,&m,&r,&dir,&dirCopy,&other,&conflict,&overwrite,&fixture};for(auto* p:fixtures)if(!missing(*p))return false;
    if(!tiny(a,true)||!tiny(other,true)||!tiny(overwrite,true)||!tiny(fixture,true)||!fileops_demo::makeDir(dir)||!fileops_demo::makeDir(empty)||!tiny(child,true))return false;
    Client ops;Handle h{};Status s{};HistorySnapshot rows{};
    if(invoke(Call::FileGuarded,0)!=Denied || ops.open()!=Ok || !submit(ops,a,b) || !tiny(b,false) ||
       ops.queueControl(ClearFinished)!=Ok || ops.historyPage(0,HistoryRows,rows)!=Ok || rows.undoCount!=1 || rows.rows!=1 || rows.entries[0].kind!=HistoryCopy ||
       !replay(ops,false)||!missing(b)||!tiny(a,false)||!replay(ops,true)||!tiny(b,false))return false;
    log("HISTORY COPY PASS\r\n");
    if(!submit(ops,b,m,Move)||!missing(b)||!tiny(m,false)||!replay(ops,false)||!tiny(b,false)||!missing(m)||!replay(ops,true)||!missing(b)||!tiny(m,false))return false;
    log("HISTORY MOVE PASS\r\n");
    if(!rename(ops,m,r)||!missing(m)||!tiny(r,false)||!replay(ops,false)||!tiny(m,false)||!missing(r)||!replay(ops,true)||!tiny(r,false)||!missing(m))return false;
    log("HISTORY RENAME PASS\r\n");
    if(!submit(ops,dir,dirCopy)||!isDir(emptyCopy)||!tiny(childCopy,false)||!replay(ops,false)||!missing(dirCopy)||!tiny(child,false)||!replay(ops,true)||!isDir(emptyCopy)||!tiny(childCopy,false))return false;
    log("HISTORY TREE PASS\r\n");
    const char* group[]={r.text(),dirCopy.text(),other.text()};
    if(!remove(ops,group,3,false)||!missing(r)||!missing(dirCopy)||!missing(other)||!replay(ops,false)||!tiny(r,false)||!tiny(childCopy,false)||!isDir(emptyCopy)||!tiny(other,false)||
       !replay(ops,true)||!missing(r)||!missing(dirCopy)||!missing(other)||!replay(ops,false)||!tiny(r,false)||!tiny(childCopy,false)||!tiny(other,false))return false;
    if(!replay(ops,false)||!missing(dirCopy)||!replay(ops,false)||!tiny(m,false)||!missing(r)||!replay(ops,false)||!tiny(b,false)||!missing(m)||!replay(ops,false)||!missing(b)||!tiny(a,false))return false;
    if(ops.historyInfo(s)!=Ok || s.done!=0 || s.total!=5)return false;
    log("HISTORY BATCH STACK PASS\r\n");
    if(!submit(ops,a,conflict)||ops.history(true,h)!=Empty || ops.historyInfo(s)!=Ok || s.done!=1 || s.total!=0)return false;
    // Same-size external write must invalidate Undo, not erase the new bytes.
    const char data[]="xyz";const WriteRequest write{address(conflict.text()),address(data),3,0};
    if(invoke(Call::FileSave,address(&write))!=Ok || ops.history(false,h)!=uint32_t(Error::conflict))return false;
    char read[4]{};uint32_t got=0;const ReadRequest req{address(conflict.text()),address(read),sizeof read,address(&got),0,0};
    if(invoke(Call::FileRead,address(&req))!=Ok || got!=3 || memcmp(read,data,3))return false;
    log("HISTORY CONFLICT PASS\r\n");
    if(!submit(ops,a,b)||!submit(ops,a,overwrite,Overwrite)||ops.history(false,h)!=uint32_t(Error::conflict)||!tiny(overwrite,false)||!tiny(b,false))return false;
    log("HISTORY OVERWRITE BARRIER PASS\r\n");
    if(ops.mutate(RenameItem,b.text(),m.text(),h)!=BadArgument)return false;
    Path b2;Path::parse("D:\\U-COPY2.TXT",b2);
    if(!rename(ops,b,b2))return false;
    const char* hard[]={b2.text()};if(!remove(ops,hard,1,true)||!missing(b2)||ops.history(false,h)!=uint32_t(Error::conflict))return false;
    log("HISTORY PERMANENT BARRIER PASS\r\n");
    return true;
}
}
