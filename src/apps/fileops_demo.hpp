#pragma once
#include "apps/context_menu_api.hpp"

namespace os::fileops_demo {
using namespace os::user;
using namespace os::fileops;
constexpr uint32_t Bytes=512*1024;
constexpr char Source[]="C:\\FO-DEMO.BIN",Source2[]="C:\\FO-MOVE.BIN",Dest[]="D:\\FO-DEMO.BIN",Dest2[]="D:\\FO-MOVE.BIN",CanceledPath[]="D:\\FO-CANCEL.BIN";
inline uint32_t stat(const char* p,FileInfo& info){const StatRequest r{address(p),address(&info)};return invoke(Call::FileStat,address(&r));}
inline bool remove(const char* p){const auto rc=invoke(Call::FileRemove,address(p));return rc==Ok || rc==uint32_t(Error::notFound);}
inline bool create(const char* p,const char* data){FileVersion version{};const SaveVersionRequest r{address(p),address(data),Bytes,0,address(&version),0};return invoke(Call::FileSaveVersion,address(&r))==Ok;}
inline bool verify(const char* p,const char* bytes){
    char buf[4096];FileInfo f{};if(stat(p,f)!=Ok || f.size!=Bytes)return false;
    for(uint32_t pos=0;pos<Bytes;pos+=sizeof buf){uint32_t n=0;const ReadRequest r{address(p),address(buf),sizeof buf,address(&n),pos,0};
        if(invoke(Call::FileRead,address(&r))!=Ok || n!=sizeof buf || memcmp(buf,bytes+pos,n))return false;}
    return true;
}
inline bool wait(Client& client,Handle h,uint32_t expected,Status& out){
    for(unsigned i=0;i<1000;++i){
        const auto rc=client.control(h,Query,out);if(rc!=Ok)return false;
        if(out.state==expected)return true;
        if(terminal(out.state) || (out.state==Conflict && expected!=Conflict))return false;
        if(!sleep(1))return false;
    }return false;
}
inline bool run(){
    // Diagnostic only; exclusively named fixtures, never overwrite arbitrary files.
    FileInfo info{};const char* fixtures[]={Source,Source2,Dest,Dest2,CanceledPath};
    for(const char* p:fixtures)if(stat(p,info)!=uint32_t(Error::notFound))return false;
    auto* bytes=static_cast<char*>(allocate(Bytes));if(!bytes)return false;
    for(uint32_t i=0;i<Bytes;++i)bytes[i]=char(i*37u+(i>>8));
    Client client;Handle first{},second{},cancel{},conflict{},skip{};Status s{},t{};
    bool ok=invoke(Call::FileTransfer,0)==Denied && ipcOpen(Endpoint)==Denied && client.open()==Ok && create(Source,bytes) && create(Source2,bytes);
    // Two independent jobs; the paused start allows deterministic control.
    if(ok)ok=client.submit(Source,Dest,StartPaused,first)==Ok && client.submit(Source2,Dest2,Move|StartPaused,second)==Ok &&
        client.control(first,Query,s)==Ok && s.state==Paused && client.control(second,Query,t)==Ok && t.state==Paused &&
        client.control(first,Resume,s)==Ok && client.control(second,Resume,t)==Ok &&
        wait(client,first,Complete,s) && wait(client,second,Complete,t) && (s.flags&Committed) && (t.flags&Committed) &&
        (s.flags&Interleaved) && (t.flags&Interleaved) &&
        s.done==Bytes && t.done==Bytes && verify(Source,bytes) && verify(Dest,bytes) && verify(Dest2,bytes) && stat(Source2,info)==uint32_t(Error::notFound);
    if(ok)log("FILEOPS PARALLEL JOBS PASS\r\n");
    if(ok)ok=client.submit(Source,CanceledPath,Move|StartPaused,cancel)==Ok && client.control(cancel,Resume,s)==Ok &&
        wait(client,cancel,Running,s) && client.control(cancel,Pause,s)==Ok && s.state==Paused && s.done>0 && s.done<s.total &&
        sleep(5) && client.control(cancel,Query,t)==Ok && t.state==Paused && t.done==s.done &&
        client.control(cancel,Cancel,s)==Ok && s.state==Canceled && stat(CanceledPath,info)==uint32_t(Error::notFound) && verify(Source,bytes);
    if(ok)log("FILEOPS CANCEL PASS\r\n");
    if(ok)ok=client.submit(Source,Dest,0,skip)==Ok && wait(client,skip,Conflict,s) && client.control(skip,Skip,s)==Ok && s.state==Skipped;
    if(ok)ok=client.submit(Source,Dest,0,conflict)==Ok && wait(client,conflict,Conflict,s) && client.control(conflict,os::fileops::Replace,s)==Ok && wait(client,conflict,Complete,s) && verify(Dest,bytes);
    if(ok)log("FILEOPS CONFLICT PASS\r\n");
    Paths paths{};Handle listed{};
    if(ok)ok=client.list(0,s,listed)==Ok && listed.id==first.id && client.describe(first,paths)==Ok && !strcmp(paths.source,Source) && !strcmp(paths.destination,Dest);
    Handle finished[]={first,second,cancel,skip,conflict};
    if(ok)for(Handle h:finished)if(client.control(h,Forget,s)!=Ok)ok=false;
    // Paste from the universal clipboard, after removing only this test's copy.
    clipboard::Api api{};clipboard::Snapshot snap{};uint32_t count=0;Handle pasted{};
    const char* list[]={Source};
    if(ok)ok=remove(Dest) && openClipboard(api)==Ok && menu::selectFiles(api,menu::Copy,list,1,&snap)==Ok &&
        menu::pasteFiles(client,api,snap,"D:\\",&pasted,1,count)==Ok && count==1 && wait(client,pasted,Complete,s) && verify(Dest,bytes) &&
        client.control(pasted,Forget,s)==Ok && api.clear(&snap,nullptr)==Ok;
    if(ok)log("FILEOPS CLIPBOARD PASTE PASS\r\n");
    // Standard Cut uses the same adapter but queues independent Move jobs.
    // The snapshot must remain live until the caller verifies every result.
    const char* cutList[]={Source,Source2};Handle moved[2]{};clipboard::Snapshot actual{};
    if(ok)ok=remove(Dest) && remove(Dest2) && create(Source2,bytes) &&
        menu::selectFiles(api,menu::Cut,cutList,2,&snap)==Ok &&
        menu::pasteFiles(client,api,snap,"D:\\",moved,2,count)==Ok && count==2 &&
        wait(client,moved[0],Complete,s) && (s.flags&Move) &&
        wait(client,moved[1],Complete,s) && (s.flags&Move) &&
        stat(Source,info)==uint32_t(Error::notFound) && stat(Source2,info)==uint32_t(Error::notFound) &&
        verify(Dest,bytes) && verify(Dest2,bytes) && api.query(&actual)==Ok &&
        actual.service==snap.service && actual.info.generation==snap.info.generation && actual.info.intent==clipboard::Cut &&
        client.control(moved[0],Forget,s)==Ok && client.control(moved[1],Forget,s)==Ok && api.clear(&snap,nullptr)==Ok;
    if(ok)log("CONTEXT FILE CUT PASTE PASS\r\n");
    // Managed Paste preflights the whole batch and consumes Cut only on success.
    Handle batch{};
    if(ok)ok=remove(Dest) && create(Source,bytes) && create(Source2,bytes) &&
        menu::selectFiles(api,menu::Cut,cutList,2,&snap)==Ok &&
        client.paste(snap,"D:\\",batch,count)==uint32_t(Error::exists) && count==0 &&
        verify(Source,bytes) && verify(Source2,bytes) && stat(Dest,info)==uint32_t(Error::notFound) &&
        remove(Dest2) && client.paste(snap,"D:\\",batch,count)==Ok && count==2 &&
        wait(client,batch,Complete,s) && wait(client,{batch.service,batch.id+1},Complete,t) &&
        stat(Source,info)==uint32_t(Error::notFound) && stat(Source2,info)==uint32_t(Error::notFound) &&
        verify(Dest,bytes) && verify(Dest2,bytes) && api.query(&actual)==Ok &&
        actual.service==snap.service && actual.info.format==clipboard::None && actual.info.generation!=snap.info.generation &&
        client.control(batch,Forget,s)==Ok && client.control({batch.service,batch.id+1},Forget,t)==Ok &&
        client.paste(snap,"D:\\",batch,count)==clipboard::Stale;
    if(ok)log("FILEOPS MANAGED PASTE PASS\r\n");
    release(bytes);
    if(ok)ok=remove(Source)&&remove(Dest)&&remove(Dest2);
    return ok;
}
inline bool makeDir(const Path& p){return invoke(Call::FileMkdir,address(p.text()))==Ok;}
inline bool filePath(const Path& root,unsigned n,Path& file){
    char name[]="ITEM00.TXT";name[4]=char('0'+n/10);name[5]=char('0'+n%10);return root.child(name,file)==Error::ok;
}
inline bool tiny(const Path& p,bool createIt){
    constexpr char value[]="abc";
    if(createIt){FileVersion v{};const SaveVersionRequest r{address(p.text()),address(value),3,0,address(&v),0};return invoke(Call::FileSaveVersion,address(&r))==Ok;}
    char b[4]{};uint32_t n=0;const ReadRequest r{address(p.text()),address(b),sizeof b,address(&n),0,0};
    return invoke(Call::FileRead,address(&r))==Ok && n==3 && !memcmp(b,value,3);
}
inline bool treePaths(const Path& root,Path& nested,Path& deep,Path& empty,Path& payload){
    return root.child("Nested directory",nested)==Error::ok && nested.child("Deep",deep)==Error::ok &&
        root.child("Empty",empty)==Error::ok && deep.child("PAYLOAD.BIN",payload)==Error::ok;
}
inline bool dirExists(const Path& p){FileInfo info{};return stat(p.text(),info)==Ok && (info.flags&Directory);}
inline bool absentPath(const Path& p){FileInfo info{};return stat(p.text(),info)==uint32_t(Error::notFound);}
inline bool verifyTree(const Path& root,const char* bytes){
    Path nested,deep,empty,payload,file;
    if(!treePaths(root,nested,deep,empty,payload) || !dirExists(root) || !dirExists(nested) || !dirExists(deep) || !dirExists(empty) || !verify(payload.text(),bytes))return false;
    for(unsigned i=0;i<20;++i)if(!filePath(root,i,file) || !tiny(file,false))return false;
    return true;
}
inline bool waitBatch(Client& client,Handle h,Status& out){
    for(unsigned i=0;i<1500;++i){
        if(client.batch(h,out)!=Ok)return false;
        if(out.state==Complete)return true;if(terminal(out.state))return false;
        if(!sleep(1))return false;
    }return false;
}
inline __declspec(noinline) bool recursive(){
    Path root,dest,duplicate,relocated,nested,deep,empty,payload,file,top,topDest,inside;
    Path::parse("C:\\Recursive test tree",root);Path::parse("D:\\Recursive test tree",dest);
    Path::parse("D:\\Recursive test tree (copy 2)",duplicate);Path::parse("C:\\FO-MOVED",relocated);
    Path::parse("C:\\FO-TOP.TXT",top);Path::parse("D:\\FO-TOP.TXT",topDest);
    if(!absentPath(root)||!absentPath(dest)||!absentPath(duplicate)||!absentPath(relocated)||!absentPath(top)||!absentPath(topDest))return false;
    if(!treePaths(root,nested,deep,empty,payload) || !makeDir(root) || !makeDir(nested) || !makeDir(deep) || !makeDir(empty) || !tiny(top,true))return false;
    for(unsigned i=0;i<20;++i)if(!filePath(root,i,file)||!tiny(file,true))return false;
    auto* bytes=static_cast<char*>(allocate(Bytes));if(!bytes)return false;
    for(uint32_t i=0;i<Bytes;++i)bytes[i]=char(i*37u+(i>>8));
    Client client;Handle h{},batch{};Status s{};FileInfo info{};
    bool ok=create(payload.text(),bytes) && client.open()==Ok && root.child("Nested directory\\Inside",inside)==Error::ok &&
        client.submit(root.text(),inside.text(),0,h)==BadArgument && absentPath(inside);
    // FAT short aliases must resolve to the same source tree, not evade the ancestry check.
    if(ok){const char* alias="C:\\RECURS~1";ok=stat(alias,info)==Ok &&
        client.submit(root.text(),"C:\\RECURS~1\\Nested directory\\Inside",0,h)==BadArgument && absentPath(inside);}
    if(ok)log("FILEOPS TREE ANCESTRY PASS\r\n");
    const uint64_t total=Bytes+20*3;
    if(ok)ok=client.submit(root.text(),dest.text(),0,h)==Ok && wait(client,h,Complete,s) &&
        s.total==total && s.done==total && (s.flags&DirectoryJob) && verifyTree(root,bytes) && verifyTree(dest,bytes) && client.control(h,Forget,s)==Ok;
    if(ok)log("FILEOPS TREE COPY PASS\r\n");
    // Conflict policy is explicit: no directory overwrite, Keep both creates a sibling.
    if(ok)ok=client.submit(root.text(),dest.text(),0,h)==Ok && wait(client,h,Conflict,s) &&
        client.control(h,os::fileops::Replace,s)==Denied && client.control(h,KeepBoth,s)==Ok &&
        wait(client,h,Complete,s) && verifyTree(dest,bytes) && verifyTree(duplicate,bytes) && client.control(h,Forget,s)==Ok;
    if(ok)log("FILEOPS TREE KEEP BOTH PASS\r\n");
    if(ok)ok=client.submit(dest.text(),relocated.text(),Move,h)==Ok && wait(client,h,Complete,s) &&
        s.total==total && s.done==total && absentPath(dest) && verifyTree(relocated,bytes) && client.control(h,Forget,s)==Ok;
    if(ok)log("FILEOPS TREE MOVE PASS\r\n");
    // Cancel after an actual transfer quantum. Every source byte remains.
    if(ok)ok=client.submit(root.text(),dest.text(),StartPaused,h)==Ok && client.control(h,Resume,s)==Ok;
    if(ok){
        bool progressed=false;
        for(unsigned i=0;i<1000;++i){if(client.control(h,Query,s)!=Ok || terminal(s.state)){ok=false;break;}
            if(s.done>0){progressed=true;break;}if(!sleep(1)){ok=false;break;}}
        ok=ok && progressed && client.control(h,Cancel,s)==Ok && s.state==Canceled && verifyTree(root,bytes) && client.control(h,Forget,s)==Ok;
    }
    if(ok)log("FILEOPS TREE CANCEL PASS\r\n");
    // This destination now exists from the canceled copy. Ordinary Paste
    // must fail before moving the unrelated top-level file.
    clipboard::Api api{};clipboard::Snapshot snap{},actual{};uint32_t count=0;
    const char* list[]={root.text(),top.text()};
    if(ok)ok=openClipboard(api)==Ok && menu::selectFiles(api,menu::Cut,list,2,&snap)==Ok &&
        client.paste(snap,"D:\\",batch,count)==uint32_t(Error::exists) && !count && tiny(top,false) && absentPath(topDest) &&
        client.paste(snap,"D:\\",batch,count,true)==Ok && count==2 && waitBatch(client,batch,s) &&
        s.total==total+3 && s.done==s.total && absentPath(root) && absentPath(top) && tiny(topDest,false) &&
        api.query(&actual)==Ok && actual.info.format==clipboard::None && client.batch(batch,s,true)==Ok;
    Path third;Path::parse("D:\\Recursive test tree (copy 3)",third);
    if(ok)ok=verifyTree(third,bytes) && verifyTree(duplicate,bytes) && verifyTree(relocated,bytes);
    if(ok)log("FILEOPS TREE BATCH PASS\r\n");
    release(bytes);return ok;
}
// Prepare real jobs for the separate transfer UI. Exclusive test filenames are
// created on disposable acceptance volumes; no user documents are modified.
inline bool transferUiPrepare(){
    Client client;Handle first{},second{},batch{};Status s{};QueueSnapshot q{};
    constexpr char A[]="C:\\TX-A.TXT",B[]="C:\\TX-B.TXT",DA[]="D:\\TX-A.TXT",DB[]="D:\\TX-B.TXT";
    constexpr char One[]="D:\\TX-RESUME.BIN",Two[]="D:\\TX-CANCEL.BIN";
    FileInfo f{};
    const char* paths[]={A,B,DA,DB,One,Two,Source,Source2};for(const auto* p:paths)if(stat(p,f)!=uint32_t(Error::notFound))return false;
    auto* data=static_cast<char*>(allocate(Bytes));if(!data)return false;memset(data,0x63,Bytes);
    bool ok=create(Source,data)&&create(Source2,data)&&client.open()==Ok&&
        client.submit(Source,One,StartPaused,first)==Ok&&client.submit(Source2,Two,StartPaused,second)==Ok;
    release(data);
    Path a,b,da,db;Path::parse(A,a);Path::parse(B,b);Path::parse(DA,da);Path::parse(DB,db);
    if(ok)ok=tiny(a,true)&&tiny(b,true)&&tiny(da,true)&&tiny(db,true)&&
        client.snapshot(0,QueueRows,q)==Ok&&q.count==2&&q.active==2&&q.paused==2&&q.entries[0].status.id==first.id;
    clipboard::Api api{};clipboard::Snapshot snap{};uint32_t n=0,flags=0;const char* items[]={A,B};
    if(ok)ok=openClipboard(api)==Ok&&menu::selectFiles(api,menu::Copy,items,2,&snap)==Ok&&
        client.paste(snap,"D:\\",batch,n,false,true,&flags)==Ok&&n==2&&(flags&ConflictHint)&&
        wait(client,batch,Conflict,s)&&wait(client,{batch.service,batch.id+1},Conflict,s)&&
        client.snapshot(0,QueueRows,q)==Ok&&q.count==4&&q.conflicts==2&&q.paused==2;
    if(ok)log("TRANSFER FIXTURE READY\r\n");
    return ok;
}
inline bool transferUiVerify(){
    const char* files[]={"D:\\TX-A.TXT","D:\\TX-B.TXT","D:\\TX-A (copy 2).TXT","D:\\TX-B (copy 2).TXT"};
    for(const auto* p:files){Path path;if(Path::parse(p,path)!=Error::ok||!tiny(path,false))return false;}
    FileInfo f{};if(stat("D:\\TX-RESUME.BIN",f)!=Ok||f.size!=Bytes||stat("D:\\TX-CANCEL.BIN",f)!=uint32_t(Error::notFound))return false;
    Client c;QueueSnapshot q{};
    return c.open()==Ok&&c.snapshot(0,QueueRows,q)==Ok&&!q.active&&q.completed==3&&q.incomplete==1;
}
constexpr char DetachedSource[]="C:\\HELLO.TXT",DetachedDestination[]="D:\\FO-DETACH.TXT";
inline bool detach(){
    Client c;Handle h{};FileInfo f{};
    return stat(DetachedDestination,f)==uint32_t(Error::notFound) && c.open()==Ok && c.submit(DetachedSource,DetachedDestination,StartPaused,h)==Ok;
}
inline bool recover(){
    Client c;Handle h{};Status s{};Paths p{};
    if(c.open()!=Ok || c.list(0,s,h)!=Ok || s.owner==current() || s.state!=Paused || c.describe(h,p)!=Ok ||
       strcmp(p.source,DetachedSource) || strcmp(p.destination,DetachedDestination) || c.control(h,Resume,s)!=Ok || !wait(c,h,Complete,s))return false;
    FileVersion a{},b{};const StatRequest ra{address(DetachedSource),address(&a)},rb{address(DetachedDestination),address(&b)};
    return invoke(Call::FileVersion,address(&ra))==Ok && invoke(Call::FileVersion,address(&rb))==Ok && !memcmp(&a,&b,sizeof a) &&
        c.control(h,Forget,s)==Ok && remove(DetachedDestination);
}
}
