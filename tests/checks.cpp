#include "core/file_changes.hpp"
#include "core/file_properties.hpp"
#include "fs/fat.hpp"
#include "storage/metadata_lock.h"
#include "x86/modules.hpp"
#include "host/image.hpp"
#include "x86/ata_wait.h"
#include "apps/file_icons.hpp"
#include "diskio.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <filesystem>
#include <iterator>

using namespace os;
using host::Disk;
using host::Image;
void moduleTests();
void conioTest();
void tuiTest();
void displayTests();
void contextMenuTests();
void graphicsTest();
void browserTest();
void desktopTest();
void sessionTest(bool write);
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s failed\n", __LINE__, #expr); std::exit(1); } } while (0)
#define EXPECT(expr, expected) do { Error e_ = (expr); if (e_ != (expected)) { std::fprintf(stderr, "line %d: %s -> %s, expected %s\n", __LINE__, #expr, message(e_), message(expected)); std::exit(1); } } while (0)
#define OK(expr) EXPECT(expr, Error::ok)

static Path path(const std::string& text) {
    Path p;
    OK(Path::parse(text.c_str(), p));
    return p;
}
static void shortcutIconTests() {
    using namespace os::app;
    using icons::FileIcon;
    struct Fixture {const char* name;const char* body;FileIcon expected;};
    static const Fixture fixtures[]={
        {"ALIAS.LNK","OSLINK1\nC:\\OS\\APPS\\EDITOR.APP\n",FileIcon::EditorApp},
        {"NOTE.LNK","OSLINK1\nC:\\HELLO.TXT\n",FileIcon::EditorApp},
        {"DATA.LNK","OSLINK1\nC:\\OS\\KERNEL.BIN\n",FileIcon::Binary},
        {"LIB.LNK","OSLINK1\nC:\\OS\\LIBS\\GUI.LIB\n",FileIcon::Library},
        {"DRIVER.LNK","OSLINK1\nC:\\OS\\DRIVERS\\VGA.DRV\n",FileIcon::Driver},
        {"TOOL.LNK","OSLINK1\nC:\\OS\\TOOLS\\WINDOW.APP\n",FileIcon::Application},
        {"FOLDER.LNK","OSLINK1\nC:\\DOCUMENTS\n",FileIcon::Folder},
        {"UNKNOWN.LNK","OSLINK1\nC:\\TEST.XYZ\n",FileIcon::Unknown},
        {"MISSING.LNK","OSLINK1\nC:\\MISSING.TXT\n",FileIcon::Unknown},
        {"NESTED.LNK","OSLINK1\nC:\\DESKTOP\\ALIAS.LNK\n",FileIcon::Unknown},
        {"BAD.LNK","OSLINK1\nC:\\OS\\APPS\\EDITOR.APP\nC:\\HELLO.TXT\n",FileIcon::Unknown},
        {"RELATIVE.LNK","OSLINK1\nC:\\OS\\APPS\\..\\APPS\\EDITOR.APP\n",FileIcon::Unknown}
    };
    Storage fs{};
    fs.read=[](const Path& p,void* dst,size_t cap,size_t& done,FileSize offset){
        done=0;if(offset)return Error::invalid;
        if(file_open::same(p.name(),"Photo.app") || file_open::same(p.name(),"Renamed.app")){
            if(cap<4096)return Error::invalid;
            uint8_t head[4096]{};
            auto word=[&](unsigned i,uint32_t v){for(unsigned j=0;j<4;++j)head[i+j]=uint8_t(v>>(8*j));};
            word(0,0x314d534fu);word(24,uint32_t(module::Id::External));word(28,uint32_t(module::Role::Program));
            const unsigned at=module::MetadataOffset;word(at,module::MetadataMagic);word(at+4,1);word(at+8,module::PhotoArt);
            memcpy(head+at+16,"Photo Viewer",13);memcpy(dst,head,sizeof head);done=sizeof head;return Error::ok;
        }
        for(const auto& f:fixtures)if(!strcmp(p.name(),f.name)){
            done=strlen(f.body);if(done>cap)done=cap;memcpy(dst,f.body,done);return Error::ok;
        }
        return Error::notFound;
    };
    fs.stat=[](const Path& p,Entry& e){
        if(!strcmp(p.name(),"MISSING.TXT"))return Error::notFound;
        e={};memcpy(e.name,p.name(),strlen(p.name())+1);e.directory=!strcmp(p.name(),"DOCUMENTS");return Error::ok;
    };
    const auto folder=path("C:\\DESKTOP");
    for(const auto& f:fixtures){Entry e{};memcpy(e.name,f.name,strlen(f.name)+1);
        CHECK(icons::isShortcut(e));CHECK(icons::fileIcon(fs,folder,e)==f.expected);
    }
    module::Id id{};
    OK(desktop::resolve(fs,path("C:\\DESKTOP\\ALIAS.LNK"),id));CHECK(id==module::Id::Editor);
    EXPECT(desktop::resolve(fs,path("C:\\DESKTOP\\NOTE.LNK"),id),Error::denied);
    EXPECT(desktop::resolve(fs,path("C:\\DESKTOP\\NESTED.LNK"),id),Error::denied);
    EXPECT(desktop::resolve(fs,path("C:\\DESKTOP\\BAD.LNK"),id),Error::invalid);
    Entry dir{};memcpy(dir.name,"folder.LNK",11);dir.directory=true;
    CHECK(!icons::isShortcut(dir) && icons::fileIcon(fs,folder,dir)==FileIcon::Folder);
    // A custom association is consulted for both direct files and shortcuts;
    // removing it falls back to the original file-format icon.
    static char config[user::AssociationCapacity]{};
    auto lookup=[](const char* name,Path& target){associations::Catalog c;return c.parse(config)&&c.lookup(config,name,target);};
    associations::Catalog catalog;CHECK(catalog.parse(associations::Defaults));
    CHECK(associations::change(associations::Defaults,catalog.count,".XYZ",associations::Editor,false,config));
    Entry doc{};strcpy(doc.name,"test.XyZ");
    CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::EditorApp);
    Entry link{};strcpy(link.name,"UNKNOWN.LNK");
    CHECK(icons::fileIcon(fs,folder,link,lookup)==FileIcon::EditorApp);
    CHECK(associations::change(associations::Defaults,catalog.count,".XYZ","D:\\Apps\\Photo.app",false,config));
    CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::PhotoApp);
    CHECK(icons::fileIcon(fs,folder,link,lookup)==FileIcon::PhotoApp);
    CHECK(associations::change(associations::Defaults,catalog.count,".XYZ","D:\\Apps\\Other.app",false,config));
    CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::Application);
    strcpy(config,associations::Defaults);
    CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::Unknown);
    strcpy(doc.name,"example.jpg");CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::PhotoApp);
    strcpy(doc.name,"Photo.app");CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::PhotoApp);
    strcpy(doc.name,"Renamed.app");CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::PhotoApp);
    module::PortableMetadata meta{};CHECK(readApplicationMetadata(fs,path("D:/Apps/Renamed.app"),meta) && !strcmp(meta.name,"Photo Viewer"));
    strcpy(doc.name,"lib.LIB");CHECK(icons::fileIcon(fs,folder,doc,lookup)==FileIcon::Library);
}
static void unit() {
    os::FileChanges changes{};
    const auto before=changes.revision;
    changes.publish('C');changes.publish('D');changes.publish('C');
    CHECK(changes.changed(before,0x03ffffffu)==12);
    CHECK(changes.changed(changes.revision,0x03ffffffu)==0);
    CHECK(changes.changed(before,4)==4);
    const auto after=changes.revision;changes.publish('D');CHECK(changes.changed(after,4)==0 && changes.changed(after,8)==8);
    changes.revision=0xffffffffu;changes.publish('E');CHECK(changes.revision==1 && changes.changed(0xffffffffu,16)==16);
    shortcutIconTests();
    Path p = path(u8"c:/Документи//лист 1/.././Звіт.txt");
    CHECK(!strcmp(p.text(), u8"C:\\Документи\\Звіт.txt"));
    Path q = path("D:\\");
    EXPECT(q.child("..", q), Error::aboveRoot);
    CHECK(q.root() && q.drive() == 'D' && p.drive() == 'C');
    EXPECT(Path::parse("C:/x/../../oops", p), Error::aboveRoot);
    EXPECT(Path::parse("C:foo", p), Error::invalid);
    EXPECT(Path::parse("C:/D:/foo", p), Error::invalid);
    EXPECT(Path::parse("C:/bad. ", p), Error::invalid);
    EXPECT(Path::parse("C:/bad\xc0\x80", p), Error::invalid);
    EXPECT(Path::parse("C:/\xed\xa0\x80", p), Error::invalid);
    EXPECT(Path::parse("C:/\xf4\x90\x80\x80", p), Error::invalid);
    EXPECT(q.child(std::string(256, 'a').c_str(), p), Error::tooLong);
    std::string four;
    for (int i = 0; i < 127; ++i) four += u8"🗂";
    OK(q.child((four+"a").c_str(), p));
    EXPECT(q.child((four+"aa").c_str(), p), Error::tooLong);

    Sector observed = 0;
    BlockDevice dev{&observed, BLOCK_SIZE, (1ull << 33) + 1,
        [](BlockDevice*) { return 0; }, [](void*) { return 0u; },
        [](void* ctx, Sector first, uint32_t, uint8_t*) {
            *static_cast<Sector*>(ctx) = first; return 0;
        }, nullptr, [](void*) { return 0; }};
    CHECK(!block_bind(0, &dev));
    CHECK(block_bind(0, &dev) != 0 && block_bind(BLOCK_SLOTS, &dev) != 0);
    BYTE buf[BLOCK_SIZE]{};
    CHECK(disk_read(0, buf, 0, 1) == RES_NOTRDY);
    CHECK(disk_initialize(0) == STA_PROTECT);
    CHECK(disk_read(0, buf, 1ull<<33, 1) == RES_OK && observed == 1ull<<33);
    CHECK(disk_write(0, buf, 0, 1) == RES_WRPRT);
    CHECK(disk_read(0, buf, UINT64_MAX, 2) == RES_PARERR);
    CHECK(disk_read(0, buf, 1ull<<33, 2) == RES_PARERR);
    CHECK(disk_read(0, buf, 0, 0) == RES_PARERR);
    CHECK(disk_read(0, nullptr, 0, 1) == RES_PARERR);
    if (sizeof(size_t) == 4) CHECK(disk_read(0, buf, 0, UINT32_MAX) == RES_PARERR);
    LBA_t n;
    WORD ss;
    DWORD erase;
    CHECK(disk_ioctl(0, GET_SECTOR_COUNT, &n) == RES_OK && n == dev.sectors);
    CHECK(disk_ioctl(0, GET_SECTOR_SIZE, &ss) == RES_OK && ss == BLOCK_SIZE);
    CHECK(disk_ioctl(0, GET_BLOCK_SIZE, &erase) == RES_OK && erase == 1);
    CHECK(disk_ioctl(0, CTRL_SYNC, nullptr) == RES_OK);
    CHECK(disk_ioctl(0, 99, &erase) == RES_PARERR);
    block_detach(0);
    CHECK(disk_status(0) & STA_NODISK);
    std::printf("size_t=%zu FSIZE=%zu LBA=%zu\n", sizeof(size_t), sizeof(FSIZE_t), sizeof(LBA_t));
}

struct Pair {
    Image c, d;
    FatVolume a{0}, b{1};
    Files files;
    void open(bool legacy, bool ro) {
        CHECK(c.open(legacy ? Disk::fat12 : Disk::fat32, false, ro));
        CHECK(d.open(legacy ? Disk::fat16 : Disk::exfat, false, ro));
        CHECK(!block_bind(0, &c.device));
        OK(files.mount('C', a));
        EXPECT(files.mount('D', b), Error::missingDrive);
        CHECK(!block_bind(1, &d.device));
        OK(files.mount('D', b));
        Space s{}, t{};
        OK(files.space('C', s));
        OK(files.space('d', t));
        CHECK(!strcmp(s.type, legacy ? "FAT12" : "FAT32"));
        CHECK(!strcmp(t.type, legacy ? "FAT16" : "exFAT"));
        auto check = [](Space x, uint64_t bytes) {
            CHECK(x.free <= x.capacity && x.capacity <= bytes && x.capacity > bytes*9/10);
            std::printf("%s free=%llu capacity=%llu\n", x.type,
                (unsigned long long)x.free, (unsigned long long)x.capacity);
        };
        check(s, (legacy ? 1 : 128)*host::MiB);
        check(t, (legacy ? 16 : 256)*host::MiB);
    }
    void close() {
        OK(files.sync('D'));
        OK(files.unmount('D'));
        OK(files.unmount('C'));
        block_detach(1);
        block_detach(0);
        CHECK(c.close() && d.close());
    }
};

static void verify(Files& f, const Path& p, const std::string& bytes) {
    Entry info{};
    OK(f.stat(p, info));
    CHECK(!info.directory && info.size == bytes.size());
    std::string buf(bytes.size()+1, '\0');
    size_t n;
    OK(f.read(p, buf.data(), buf.size(), n));
    CHECK(n == bytes.size() && !memcmp(buf.data(), bytes.data(), n));
}
static void metadataLocksTest(bool write) {
    Pair pair;pair.open(false,false);
    const std::string contents="metadata locking regression";
    const auto cdir=path("C:/LockTest"),ddir=path("D:/LockTest");
    const auto cfile=path("C:/LockTest/record.txt"),dfile=path("D:/LockTest/record.txt");
    Entry entry{};Space space{};
    MetadataLockStats before{};metadata_lock_stats(&before);
    if(write){
        MetadataLease lease{},journal{};
        CHECK(metadata_lock_try(0,0,META_FAT,&lease)==1);
        EXPECT(pair.a.stat(path("C:/"),entry),Error::busy);
        OK(pair.b.stat(path("D:/"),entry));
        CHECK(!metadata_lock_release(&lease));
        CHECK(metadata_lock_try(0,META_DIRECTORY,0,&lease)==1);
        OK(pair.a.stat(path("C:/"),entry));
        EXPECT(pair.a.mkdir(cdir),Error::busy);
        OK(pair.b.mkdir(ddir));
        CHECK(!metadata_lock_release(&lease));
        CHECK(metadata_lock_try(0,0,META_INFO,&lease)==1);
        EXPECT(pair.a.space(space),Error::busy);
        OK(pair.a.stat(path("C:/"),entry));
        CHECK(!metadata_lock_release(&lease));
        OK(pair.a.mkdir(cdir));
        FileHandle c{},d{},other{};
        OK(pair.a.createNew(c,cfile));
        OK(pair.b.createNew(d,dfile));
        CHECK(metadata_lock_try(1,0,META_JOURNAL,&journal)==0);
        EXPECT(pair.b.createNew(other,path("D:/second.txt")),Error::busy);
        // Read paths can flush dirty FatFs windows while a writer is open.
        CHECK(metadata_lock_try(1,META_DIRECTORY,0,&lease)==1);
        EXPECT(pair.b.stat(ddir,entry),Error::busy);
        CHECK(!metadata_lock_release(&lease));
        EXPECT(pair.b.closeWrite(other),Error::invalid);
        OK(pair.a.write(c,contents.data(),contents.size()));
        OK(pair.b.write(d,contents.data(),contents.size()));
        OK(pair.a.closeWrite(c));OK(pair.b.closeWrite(d));
        CHECK(metadata_lock_try(1,0,META_JOURNAL,&journal)==1);
        CHECK(!metadata_lock_release(&journal));
        // Existing directory triggers WAL abort and invalidates the mount.
        EXPECT(pair.b.mkdir(ddir),Error::exists);
        CHECK(metadata_lock_try(1,META_DIRECTORY,0,&lease)==1);
        EXPECT(pair.b.stat(ddir,entry),Error::busy);
        CHECK(!metadata_lock_release(&lease));
        OK(pair.b.mkdir(path("D:/AfterAbort")));
    }
    verify(pair.files,cfile,contents);verify(pair.files,dfile,contents);
    OK(pair.files.stat(path("D:/AfterAbort"),entry));CHECK(entry.directory);
    pair.close();MetadataLockStats after{};metadata_lock_stats(&after);
    CHECK(!after.active&&after.invalid==before.invalid);
    // Six explicit lease collisions; the second writer is rejected by the
    // independent open-handle ownership check, not by the lease table.
    if(write)CHECK(after.conflicts>=before.conflicts+6&&after.peak>=2);
}
static void transactionalFatTest(bool write){
    Pair pair;pair.open(false,false);
    const std::string original(513,'s'),left(100,'a'),right(100,'b'),large(6000,'z');
    for(char drive:{'C','D'}){
        auto& v=drive=='C'?pair.a:pair.b;
        const auto root=std::string(1,drive)+":/";
        const auto a=path(root+"Left/one.txt"),b=path(root+"Right/two.txt");
        if(write){
            OK(pair.files.mkdir(path(root+"Left")));OK(pair.files.mkdir(path(root+"Right")));
            OK(pair.files.create(a,original.data(),original.size()));OK(pair.files.create(b,original.data(),original.size()));
            PreparedAppend x{},y{},conflict{};
            OK(v.prepareAppend(a,original.size(),left.data(),left.size(),11,x));
            OK(v.prepareAppend(b,original.size(),right.data(),right.size(),22,y));
            BlockTransactionStats stats{};block_tx_stats(&stats);CHECK(stats.active==2);
            verify(pair.files,a,original);verify(pair.files,b,original);
            EXPECT(v.prepareAppend(a,original.size(),right.data(),right.size(),33,conflict),Error::busy);
            EXPECT(v.finishAppend(x,22,true),Error::invalid);
            EXPECT(v.mkdir(path(root+"Blocked")),Error::busy);
            OK(v.finishAppend(x,11,true));OK(v.finishAppend(y,22,true));
            verify(pair.files,a,original+left);verify(pair.files,b,original+right);
            Space before{},after{};OK(pair.files.space(drive,before));
            OK(v.prepareAppend(a,original.size()+left.size(),large.data(),large.size(),11,x));
            OK(v.finishAppend(x,11,false));verify(pair.files,a,original+left);
            OK(pair.files.space(drive,after));CHECK(before.free==after.free);
            OK(v.prepareAppend(a,original.size()+left.size(),large.data(),large.size(),11,x));
            OK(v.finishAppend(x,11,true));OK(pair.files.space(drive,after));CHECK(after.free<before.free);
            SaveTransaction save{};const std::string replacement(9000,'e');
            OK(pair.files.beginSave(b,replacement.data(),replacement.size(),save));save.owner=44;
            SaveTransaction other{};const std::string changed(10000,'f');
            OK(pair.files.beginSave(a,changed.data(),changed.size(),other));other.owner=55;
            OK(pair.files.prepareSaveStep(save,replacement.data(),replacement.size()));
            CHECK(save.done==0&&save.prepared.transaction.token);
            // A directory mutation may prepare independently, or conflict at
            // sector granularity; an implicit writer must not bypass claims.
            const auto mkdir=pair.files.mkdir(path(root+"Busy"));
            CHECK(mkdir==Error::ok||mkdir==Error::busy);
            EXPECT(pair.files.commitSave(other),Error::busy);
            verify(pair.files,b,original+right);
            verify(pair.files,a,original+left+large);
            const auto rc=pair.files.prepareSaveStep(other,changed.data(),changed.size());
            CHECK(rc==Error::ok||rc==Error::busy);
            CHECK(other.done==0);
            OK(pair.files.finishSaveStep(save));
            if(rc==Error::busy)OK(pair.files.prepareSaveStep(other,changed.data(),changed.size()));
            CHECK(other.prepared.transaction.token);
            EXPECT(pair.files.commitSave(save),Error::busy);
            // Cancellation aborts the prepared bank, not the document.
            OK(pair.files.abortSave(other));
            OK(pair.files.commitSave(save));
            CHECK(!pair.files.recoveryPending(drive));
            // FileOps uses the explicit backend as well, without an ABI change.
            const auto copied=path(root+"Right/copied.txt");
            TransferState transfer{};OK(pair.files.fileTransfer(b,copied,TransferPhase::Begin,false,false,transfer));
            while(transfer.done<transfer.total)OK(pair.files.fileTransfer(b,copied,TransferPhase::Step,false,false,transfer));
            OK(pair.files.fileTransfer(b,copied,TransferPhase::Commit,false,false,transfer));
            verify(pair.files,copied,replacement);
        }
        verify(pair.files,a,original+left+large);verify(pair.files,b,std::string(9000,'e'));
    }
    pair.close();BlockTransactionStats stats{};block_tx_stats(&stats);CHECK(!stats.active&&!stats.pending);
    if(write)CHECK(stats.peak>=2&&stats.aborted>=6&&stats.explicitCommitted>=10);
}
static void absent(Files& f, const Path& p) {
    Entry info{};
    EXPECT(f.stat(p, info), Error::notFound);
}
static void mutationTest(bool write){
    Pair pair;pair.open(false,false);
    for(char drive:{'C','D'}){
        auto& f=pair.files;auto& v=drive=='C'?pair.a:pair.b;
        const auto root=std::string(1,drive)+":/";
        const auto left=path(root+"Mutation left"),right=path(root+"Mutation right");
        const auto a=path(root+"Mutation left/one.txt"),b=path(root+"Mutation right/two.txt");
        const auto renamed=path(root+"Mutation left/renamed.txt"),cancelled=path(root+"Mutation right/cancelled.txt");
        const auto created=path(root+"Mutation left/new.txt"),missing=path(root+"Mutation left/missing.txt");
        if(write){
            OK(f.mkdir(left));OK(f.mkdir(right));OK(f.create(a,"one",3));OK(f.create(b,"two",3));
            PreparedMutation x{},y{},collision{};bool supported=false;
            OK(f.prepareMutation({MutationKind::Rename,&a,&renamed},11,x,supported));
            CHECK(supported&&x.bank.transaction.token);
            OK(f.prepareMutation({MutationKind::Rename,&b,&cancelled},22,y,supported));
            CHECK(supported&&y.bank.transaction.token);
            verify(f,a,"one");verify(f,b,"two");absent(f,renamed);absent(f,cancelled);
            EXPECT(f.prepareMutation({MutationKind::Remove,&a},33,collision,supported),Error::busy);
            EXPECT(f.finishMutation(x,22,true),Error::invalid);
            EXPECT(f.unmount(drive),Error::busy);
            OK(f.finishMutation(x,11,true));OK(f.finishMutation(y,22,false));
            absent(f,a);verify(f,renamed,"one");verify(f,b,"two");absent(f,cancelled);
            // Every step observes the earlier steps in its private overlay.
            const Mutation failed[]={{MutationKind::Remove,&renamed},{MutationKind::Remove,&missing}};
            PreparedAppend batch{};
            EXPECT(v.prepareMutations(failed,2,44,batch),Error::notFound);
            CHECK(!batch.transaction.token);verify(f,renamed,"one");
            const Mutation steps[]={{MutationKind::Rename,&renamed,&a},{MutationKind::Remove,&b},
                                    {MutationKind::Create,&created,nullptr,"new",3}};
            OK(v.prepareMutations(steps,3,44,batch));
            verify(f,renamed,"one");verify(f,b,"two");absent(f,a);absent(f,created);
            OK(v.finishAppend(batch,44,true));
            // Guarded FileOps rename/delete and publication use the same backend.
            OK(f.mutate(a,&renamed,false,3));
            EXPECT(f.mutate(renamed,nullptr,false,4),Error::conflict);
            OK(f.mutate(renamed,nullptr,false,3));
            const std::string large(CopyBuffer+513,'x');
            OK(f.create(renamed,large.data(),large.size()));
            OK(f.save(renamed,"replacement",11));
            const auto bin=path(root+"Recycle"),slot=path(root+"Recycle/R0000001");
            const auto item=path(root+"Recycle/R0000001/ITEM"),origin=path(root+"Recycle/R0000001/ORIGIN.TXT");
            OK(f.mkdir(bin));
            const auto unrelated=path(root+"Mutation right/pending.txt");
            OK(f.create(unrelated,"old",3));SaveTransaction pending{};
            OK(f.beginSave(unrelated,"pending",7,pending));
            OK(f.mutate(left,&item,true,0,MutationIntent::Trash));
            absent(f,left);verify(f,path(root+"Recycle/R0000001/ITEM/new.txt"),"new");
            verify(f,origin,std::string(left.text(),strlen(left.text())+1));
            OK(f.abortSave(pending));verify(f,unrelated,"old");
            OK(f.mutate(item,&left,true,0,MutationIntent::Restore));
            absent(f,slot);verify(f,created,"new");
            const auto trashFile=path(root+"Purge me.txt");
            OK(f.create(trashFile,"purge",5));
            OK(f.mutate(trashFile,&item,false,5,MutationIntent::Trash));
            OK(f.mutate(item,nullptr,false,5,MutationIntent::Purge));
            absent(f,slot);absent(f,trashFile);
        }
        absent(f,a);absent(f,b);absent(f,cancelled);verify(f,created,"new");
        verify(f,renamed,"replacement");CHECK(!f.recoveryPending(drive));
    }
    pair.close();BlockTransactionStats stats{};block_tx_stats(&stats);CHECK(!stats.active&&!stats.pending);
}
static bool collect(void* ctx, const Entry& item) {
    static_cast<std::vector<Entry>*>(ctx)->push_back(item);
    return true;
}
static decltype(BlockDevice::read) realRead;
static int readBudget;
static int failOnce(void* ctx, Sector lba, uint32_t count, uint8_t* buf) {
    if (readBudget >= 0 && (readBudget -= (int)count) < 0) return -1;
    return realRead(ctx, lba, count, buf);
}
static void casingTest(bool write) {
    Pair pair;pair.open(false,!write);auto& f=pair.files;
    for(char drive:{'C','D'}) {
        const std::string root=std::string(1,drive)+":/";
        auto make=[&](const char* name){return path(root+name);};
        auto folder=make("CaseFolder"),lookup=make("CASEFOLDER/mIXED.tXT");
        auto original=make("CaseFolder/Mixed.txt"),lower=make("CaseFolder/mixed.txt");
        auto unicode=make(u8"CaseFolder/\u041f\u0440\u0438\u0432\u0456\u0442 File.txt");
        auto unicodeLookup=make(u8"CASEFOLDER/\u041f\u0420\u0418\u0412\u0406\u0422 FILE.TXT");
        auto shortFile=make("CaseFolder/lower.bin");
        if(write) {
            OK(f.mkdir(folder));
            EXPECT(f.mkdir(make("CASEFOLDER")),Error::exists);
            OK(f.create(original,"old",3));
            OK(f.create(unicode,"utf8",4));
            OK(f.create(shortFile,"copy",4));
            EXPECT(f.create(lookup,"duplicate",9),Error::exists);
            EXPECT(f.create(unicodeLookup,"duplicate",9),Error::exists);
            bool same=false;
            OK(f.sameFile(original,lookup,same));CHECK(same);
            OK(f.sameFile(unicode,unicodeLookup,same));CHECK(same);
            OK(f.sameFile(original,shortFile,same));CHECK(!same);
            EXPECT(f.copy(original,lookup,Replace::yes),Error::exists);
            OK(f.save(lookup,"saved",5));
            Entry info{};OK(f.stat(lookup,info));CHECK(!strcmp(info.name,"Mixed.txt"));
            OK(f.copy(shortFile,lookup,Replace::yes));
            OK(f.stat(lookup,info));CHECK(!strcmp(info.name,"Mixed.txt"));
            // A case-only rename is intentional, unlike a save/overwrite.
            OK(f.rename(original,lower));
            OK(f.rename(folder,make("CASEfolder")));
            // A FAT32 LFN alias is also an identity, not a spelling to write.
            if(drive=='C') {
                auto longName=make("CASEfolder/Long Mixed Name.txt");
                OK(f.create(longName,"old",3));
                auto alias=make("CASEfolder/LONGMI~1.TXT");
                OK(f.stat(alias,info));CHECK(!strcmp(info.name,"Long Mixed Name.txt"));
                OK(f.sameFile(longName,alias,same));CHECK(same);
                OK(f.save(alias,"alias",5));
                OK(f.stat(alias,info));CHECK(!strcmp(info.name,"Long Mixed Name.txt"));
                alias=make("CASEfolder/MIXED.TXT");
                OK(f.sameFile(lower,alias,same));CHECK(same);
            }
        }
        Entry info{};
        OK(f.stat(make("casefolder"),info));CHECK(info.directory && !strcmp(info.name,"CASEfolder"));
        OK(f.stat(lookup,info));CHECK(!strcmp(info.name,"mixed.txt"));
        OK(f.stat(unicodeLookup,info));CHECK(!strcmp(info.name,u8"\u041f\u0440\u0438\u0432\u0456\u0442 File.txt"));
        OK(f.stat(shortFile,info));CHECK(!strcmp(info.name,"lower.bin"));
        CHECK((info.created>>16)!=0 && (info.modified>>16)!=0);
        CHECK(info.accessTime==(drive=='D'));
        char dateText[32];properties::date(info.created,true,dateText);CHECK(strcmp(dateText,"Not recorded"));
        verify(f,lookup,"copy");verify(f,unicodeLookup,"utf8");verify(f,shortFile,"copy");
        std::vector<Entry> items;OK(f.list(make("CASEFOLDER"),collect,&items));CHECK(items.size()==(drive=='C'?4u:3u));
        bool names[3]{};
        for(auto& item:items) {
            CHECK((item.created>>16)!=0 && (item.modified>>16)!=0);
            if(!strcmp(item.name,"mixed.txt"))names[0]=true;
            if(!strcmp(item.name,u8"\u041f\u0440\u0438\u0432\u0456\u0442 File.txt"))names[1]=true;
            if(!strcmp(item.name,"lower.bin"))names[2]=true;
        }
        CHECK(names[0] && names[1] && names[2]);
        if(drive=='C') {
            auto alias=make("CASEfolder/LONGMI~1.TXT");
            OK(f.stat(alias,info));CHECK(!strcmp(info.name,"Long Mixed Name.txt"));
            verify(f,alias,"alias");
        }
    }
    pair.close();
}
static void pairTest(bool write) {
    Pair pair;
    pair.open(false, !write);
    Files& f = pair.files;
    Path docs = path(u8"C:\\Документи"), copies = path(u8"D:\\Копії");
    Path a = path(u8"C:\\Документи\\Звіт.txt"), b = path(u8"D:\\Копії\\Звіт.txt"),
         c = path(u8"C:\\Документи\\Звіт назад.txt");
    std::string bytes = u8"Звіт\r\n";
    while (bytes.size() < 3*CopyBuffer+137) bytes.push_back((char)(bytes.size()*37));
    std::string name;
    for (int i=0; i<125; ++i) name += u8"їЄ";
    name += " .txt";
    Path nested = path(u8"C:/Документи/Вкладена папка");
    Path longName;
    OK(nested.child(name.c_str(), longName));
    Path zero = path("D:/empty");
    Path failed = path("D:/partial.tmp");
    Path existing = path("D:/existing.txt");
    if (write) {
        Space before, after;
        OK(f.space('D', before));
        OK(f.mkdir(docs)); OK(f.mkdir(copies)); OK(f.mkdir(nested));
        OK(f.create(a, bytes.data(), bytes.size()));
        EXPECT(f.remove(docs), Error::denied);
        EXPECT(f.create(a, "x", 1), Error::exists);
        OK(f.copy(a,b));
        EXPECT(f.copy(a,b), Error::exists);
        OK(f.copy(b,c));
        EXPECT(f.copy(a,path(u8"c:/документи/звіт.TXT"),Replace::yes),Error::exists);
        EXPECT(f.copy(b,path(u8"d:/копії/звіт.TXT"),Replace::yes),Error::exists);
        OK(f.copy(a,c,Replace::yes));
        OK(f.create(longName, nullptr, 0));
        std::vector<Entry> items;
        OK(f.list(nested, collect, &items));
        CHECK(items.size() == 1 && items[0].name == name && !items[0].directory);
        OK(f.copy(longName, zero));
        Path renamed = path(u8"C:/Документи/Вкладена папка/Нова назва");
        OK(f.rename(longName,renamed));
        absent(f,longName);
        EXPECT(f.rename(renamed,b), Error::crossDevice);
        OK(f.remove(renamed));
        OK(f.remove(nested));
        OK(f.space('D',after));
        CHECK(after.free < before.free);
        EXPECT(f.copy(a,path("Z:/lost")), Error::missingDrive);
        OK(f.create(existing,"old",3));
        EXPECT(f.copy(existing,path("D:/EXISTING.TXT"),Replace::yes),Error::exists);
        realRead = pair.c.device.read;
        pair.c.device.read = failOnce;
        for (bool overwrite : {false,true}) {
            readBudget = 44; // after first full copy buffer and before the end
            EXPECT(f.copy(a, overwrite ? existing : failed, Replace::yes), Error::io);
            CHECK(readBudget < 0);
            absent(f,failed);
            verify(f,existing,"old");
            verify(f,a,bytes);
        }
        pair.c.device.read = realRead;
        OK(f.copy(a,existing,Replace::yes));
        OK(f.save(existing,"edited",6));
        verify(f,existing,"edited");
        OK(f.save(existing,bytes.data(),bytes.size()));
        EXPECT(f.save(failed,"x",1),Error::notFound);
        EXPECT(f.save(docs,"x",1),Error::denied);
    } else {
        EXPECT(f.copy(a,failed), Error::readOnly);
        EXPECT(f.mkdir(nested), Error::readOnly);
    }
    verify(f,a,bytes); verify(f,b,bytes); verify(f,c,bytes);
    verify(f,existing,bytes); verify(f,zero,"");
    absent(f,failed);
    char tail[200];
    size_t n;
    OK(f.read(c,tail,sizeof(tail),n,bytes.size()-137));
    CHECK(n == 137 && !memcmp(tail,bytes.data()+bytes.size()-137,137));
    EXPECT(f.read(a,tail,sizeof(tail),n,(1ull<<32)+1), Error::invalid);
    std::vector<Entry> root;
    OK(f.list(path("D:/"),collect,&root));
    CHECK(root.size()==3 && root[0].directory && !strcmp(root[0].name,u8"Копії"));
    std::printf("3 x %zu bytes compared including final 137 bytes\n", bytes.size());
    pair.close();
}
static void legacyTest(bool write) {
    Pair pair;
    pair.open(true, !write);
    Files& f = pair.files;
    verify(f, path("C:/LEGACY.TXT"), "FAT12");
    verify(f, path("D:/LEGACY.TXT"), "FAT16");
    Path src = path("D:/large.bin"), dst = path("C:/full.bin");
    std::string data(host::MiB+1,'x');
    if (write) {
        OK(f.create(src, data.data(), data.size()));
        Space before, after;
        OK(f.space('C',before));
        EXPECT(f.copy(src,dst), Error::noSpace);
        OK(f.space('C',after));
        CHECK(before.free == after.free);
    }
    verify(f, src, data);
    absent(f,dst);
    pair.close();
}
static void systemTest(const char* folder, bool exported) {
    Pair pair;
    pair.open(false,true);
    Files& f=pair.files;
    Entry entry{};
    OK(f.stat(path("C:/OS"),entry));
    CHECK(entry.directory && entry.system && entry.hidden);
    for (const char* name : {"KERNEL.BIN","VERSION.TXT"}) {
        std::ifstream in(std::filesystem::path(folder)/name,std::ios::binary);
        CHECK(in.is_open());
        std::string expected(std::istreambuf_iterator<char>(in), {});
        CHECK(!expected.empty());
        Path file=path(std::string("C:/OS/")+name);
        OK(f.stat(file,entry));
        CHECK(entry.readOnly && entry.system && entry.archive);
        CHECK(entry.hidden==(!strcmp(name,"KERNEL.BIN")));
        CHECK(!strcmp(entry.name,!strcmp(name,"KERNEL.BIN")?"kernel.bin":"version.txt"));
        verify(f,file,expected);
        if (exported && entry.hidden) verify(f,path("D:/KERNEL.BIN"),expected);
        std::printf("FatFs C:/OS/%s matched %zu bytes\n",name,expected.size());
    }
    for (auto directory : {"C:/OS/Drivers","C:/OS/Apps","C:/OS/System","C:/OS/Tools","C:/OS/Libs","C:/OS/Libs/FileTypes","C:/OS/Configs","C:/OS/Apps/Settings"}) {
        OK(f.stat(path(directory),entry));
        CHECK(entry.directory && entry.system);
        CHECK(!strcmp(entry.name,strrchr(directory,'/')+1));
    }
    OK(f.stat(path("C:/OS/CONFIGS/SETTINGS.CFG"),entry));CHECK(!strcmp(entry.name,"settings.cfg"));
    {
        std::ifstream in(std::filesystem::path(folder)/"assoc.cfg",std::ios::binary);
        if(in.is_open()){
            const std::string expected(std::istreambuf_iterator<char>(in),{});
            const auto file=path("C:/OS/Configs/assoc.cfg");
            OK(f.stat(file,entry));CHECK(!strcmp(entry.name,"assoc.cfg")&&!entry.directory);
            verify(f,file,expected);
        }
    }
    {
        std::ifstream in(std::filesystem::path(folder)/"drivers.cfg",std::ios::binary);
        if(in.is_open()){
            const std::string expected(std::istreambuf_iterator<char>(in),{});
            const auto file=path("C:/OS/Configs/drivers.cfg");
            OK(f.stat(file,entry));CHECK(!strcmp(entry.name,"drivers.cfg")&&!entry.directory);
            verify(f,file,expected);
        }
    }
    OK(f.stat(path("C:/DESKTOP"),entry));CHECK(entry.directory && !strcmp(entry.name,"Desktop"));
    for (auto& spec : os::module::all) {
        std::ifstream in(std::filesystem::path(folder)/spec.name,std::ios::binary);
        CHECK(in.is_open());
        std::string expected(std::istreambuf_iterator<char>(in), {});
        CHECK(os::module::valid(spec,reinterpret_cast<const uint8_t*>(expected.data()),expected.size()));
        Path file=path(spec.path);
        if(os::module::formatLibrary(spec.id)){
            const auto legacy=path(std::string("C:/OS/Libs/")+spec.name);
            CHECK(f.stat(legacy,entry)==Error::notFound);
        }
        OK(f.stat(file,entry));
        CHECK(entry.readOnly && entry.system && entry.archive && !entry.hidden);
        char actual[13];os::module::diskFilename(spec.id,actual);CHECK(!strcmp(entry.name,actual));
        verify(f,file,expected);
        std::printf("FatFs %s matched %zu bytes\n",spec.path,expected.size());
    }
    pair.close();
}
static void editorReadback() {
    Image c;
    FatVolume volume(0);
    Files fs;
    CHECK(c.open(Disk::fat32,false,true));
    CHECK(!block_bind(0,&c.device));
    OK(fs.mount('C',volume));
    verify(fs,path("C:/PAGES/ITEM01.TXT"),"paging test\r\nabc");
    verify(fs,path("C:/PAGES/ITEM02.TXT"),"paging test\r\n");
    std::vector<Entry> entries;
    OK(fs.list(path("C:/PAGES"),collect,&entries));
    CHECK(entries.size()==17);
    for (auto& item : entries) CHECK(!std::strstr(item.name,".TMP") && !std::strstr(item.name,".BAK"));
    OK(fs.unmount('C'));
    block_detach(0);
    CHECK(c.close());
}
static void guestTest(bool reverse) {
    Pair pair;
    pair.open(false, true);
    const std::string hello = "Hello from OS!\r\nThis file lives on C: (FAT32).\r\n"
                              "Try F5 to copy it to D: (exFAT).\r\n";
    verify(pair.files, path("C:/HELLO.TXT"), hello);
    verify(pair.files, path("D:/out/HELLO.TXT"), hello);
    verify(pair.files, path(u8"C:/Привіт.txt"), u8"Привіт, світе!\r\n");
    verify(pair.files, path(u8"D:/out/Привіт.txt"), u8"Привіт, світе!\r\n");
    std::puts("VM: both UTF-8 paths and 27-byte contents matched");
    if (reverse) verify(pair.files, path("C:/back/HELLO.TXT"), hello);
    else absent(pair.files, path("C:/back/HELLO.TXT"));
    std::printf("VM: %u files match all %zu bytes\n", reverse?3:2, hello.size());
    pair.close();
}
// Deterministic port/clock samples. One million polls is not a duration.
static uint32_t tick, step, busy;
static uint8_t finalStatus;
static uint32_t clockSample() { tick+=step; return tick; }
static uint8_t portSample() {
    if (busy) { --busy; return 0xc0; }
    return finalStatus;
}
static void deadlineTest() {
    AtaWait w{};
    tick=UINT32_MAX-500; step=40000; busy=1100000; finalStatus=0x50;
    CHECK(ata_poll(&w,0,1,portSample,clockSample)==ATA_OK && w.polls==1100001);
    static unsigned checkpoints;
    tick=0;step=40000;busy=2048;finalStatus=0x50;checkpoints=0;
    CHECK(ata_poll_scheduled(&w,0,1,portSample,clockSample,[](int waiting){CHECK(waiting==1);++checkpoints;})==ATA_OK && checkpoints==8);
    tick=UINT32_MAX-500; step=ATA_TIMEOUT_TICKS/2; busy=2000;
    CHECK(ata_poll(&w,0,1,portSample,clockSample)==ATA_TIMEOUT && w.polls==512);
    busy=0; finalStatus=0x58;
    CHECK(ata_poll(&w,1,1,portSample,clockSample)==ATA_OK);
    CHECK(ata_poll(&w,0,1,portSample,clockSample)==ATA_TIMEOUT);
    for (uint8_t s : {0,0xff,0x51,0x70}) {
        finalStatus=s;
        CHECK(ata_poll(&w,0,1,portSample,clockSample)==ATA_ERROR);
    }
    step=0; finalStatus=0xc0;
    CHECK(ata_poll(&w,0,1,portSample,clockSample)==ATA_NO_CLOCK);
    std::puts("IDE delayed ready >1M, wrap, deadline, DRQ, ERR/DF, absent and stopped clock OK");
}
static decltype(BlockDevice::sync) realSync;
static unsigned syncFailures, syncCalls;
static int failSync(void* ctx) {
    if (++syncCalls<=syncFailures) return -1;
    return realSync(ctx);
}
static void faultTest(bool write) {
    Pair pair;
    pair.open(false,!write);
    Files& f=pair.files;
    const Path src=path("C:/payload.bin"), dst=path("D:/saved.bin");
    std::string data(CopyBuffer*3+137,'a');
    for (size_t i=0;i<data.size();++i) data[i]=char(i*37);
    if (write) {
        OK(f.create(src,data.data(),data.size()));
        OK(f.create(dst,"old",3));
        realSync=pair.d.device.sync;
        for (bool editor : {false,true}) for (unsigned faults : {1u,2u}) {
            syncCalls=0; syncFailures=faults;
            pair.d.device.sync=failSync;
            Error primary=Error::ok;
            Error rc=editor ? f.save(dst,data.data(),data.size(),&primary) :
                              f.copy(src,dst,Replace::yes,&primary);
            pair.d.device.sync=realSync;
            CHECK(syncCalls==2);
            CHECK(faults==1 ? rc==Error::io : rc==Error::recovery && primary==Error::io);
            std::printf("%s CTRL_SYNC failures=%u calls=%u result=%s primary=%s\n",
                        editor?"editor":"copy",faults,syncCalls,message(rc),message(faults==1?rc:primary));
            verify(f,dst,"old");
            verify(f,src,data);
        }
    }
    verify(f,src,data);
    verify(f,dst,"old");
    std::vector<Entry> entries;
    OK(f.list(path("D:/"),collect,&entries));
    CHECK(entries.size()==1 && !strcmp(entries[0].name,"saved.bin") && entries[0].size==3);
    std::puts("source 49289 matched; D:/saved.bin=old, 3 bytes, only entry; no TMP/BAK");
    pair.close();
}
static void versionTest(bool write) {
    Pair pair;pair.open(false,!write);
    for(char drive : {'C','D'}) {
        const std::string root=std::string(1,drive)+":/";
        const auto doc=path(root+"Version.txt"), alias=path(root+"VERSION.TXT");
        const auto other=path(root+"other.cfg"), marker=path(root+"OSRECV.JRN");
        auto& f=pair.files;
        if(write) {
            FileVersion first{},second{},after{};
            OK(f.saveVersion(doc,"abc",3,nullptr,first));
            // Published FIPS SHA-256 test vector; includes any embedded NULs
            // in actual file data rather than hashing a C string.
            const uint8_t digest[]={0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
                                    0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
            CHECK(first.size==3 && !memcmp(first.digest,digest,32));
            char data[10];size_t n=0;
            OK(f.readVersion(alias,data,sizeof data,n,second));
            CHECK(n==3 && !memcmp(data,"abc",3) && !memcmp(&first,&second,sizeof first));
            OK(f.saveVersion(doc,"def",3,&first,after));
            EXPECT(f.saveVersion(alias,"ghi",3,&second,first),Error::conflict);
            verify(f,doc,"def"); // same-size edit, case alias, stale token
            EXPECT(f.saveVersion(doc,"new",3,nullptr,first),Error::conflict);
            OK(f.saveVersion(other,"x",1,nullptr,first));
            OK(f.copy(other,doc,Replace::yes));
            EXPECT(f.saveVersion(doc,"ghi",3,&after,first),Error::conflict);
            verify(f,doc,"x");
            OK(f.remove(doc));
            EXPECT(f.saveVersion(doc,"ghi",3,&after,first),Error::conflict);
            auto binary=path(root+"binary.cfg");const char bytes[]={'a',0,'b'};
            OK(f.saveVersion(binary,bytes,sizeof bytes,nullptr,first));
            OK(f.version(binary,second));CHECK(!memcmp(&first,&second,sizeof first));
            OK(f.saveVersion(doc,"final",5,nullptr,first));
            OK(f.saveVersion(doc,"final!",6,&first,after)); // token advances on save
            EXPECT(f.create(marker,"x",1),Error::denied);
            EXPECT(f.remove(marker),Error::denied);
            EXPECT(f.rename(other,marker),Error::denied);
            absent(f,marker);
        }
        verify(f,doc,"final!");verify(f,other,"x");
        if(drive=='C' || write)absent(f,marker);
    }
    // Interrupted/corrupt journal is not permission to guess which copy is
    // valid. Only the raw test driver may create the reserved marker.
    const auto damaged=path("D:/OSRECV.JRN");
    if(write){
        FileHandle fhandle;OK(pair.b.createNew(fhandle,damaged));OK(pair.b.write(fhandle,"partial",7));OK(pair.b.closeWrite(fhandle));OK(pair.b.sync());
    }else{
        CHECK(pair.files.recoveryPending('D'));
        verify(pair.files,damaged,"partial");verify(pair.files,path("D:/Version.txt"),"final!");
        EXPECT(pair.files.create(path("D:/blocked.txt"),"x",1),Error::recovery);
        EXPECT(pair.files.remove(damaged),Error::denied);
    }
    pair.close();
}

// Abrupt process exit immediately AFTER a physical image sync: no f_close,
// unmount, OS shutdown or destructor. A fresh process mounts the same bytes.
static unsigned crashAt,crashSyncs;
static int crashSync(void* ctx) {
    const auto rc=realSync(ctx);if(rc==0 && ++crashSyncs==crashAt){
        std::printf("CRASH after durable sync %u\n",crashSyncs);std::fflush(stdout);std::_Exit(77);
    }
    return rc;
}
static void mutationCrash(char drive,unsigned phase,bool write){
    Pair pair;pair.open(false,false);
    auto& f=pair.files;auto& v=drive=='C'?pair.a:pair.b;
    auto& device=drive=='C'?pair.c.device:pair.d.device;
    const auto root=std::string(1,drive)+":/";
    const auto old=path(root+"Old.txt"),scratch=path(root+"Scratch.txt"),backup=path(root+"Backup.txt"),marker=path(root+"Marker.txt");
    if(write){
        OK(f.create(old,"old",3));OK(f.create(scratch,"new",3));OK(f.create(marker,"journal",7));OK(v.sync());
        const Mutation steps[]={{MutationKind::Rename,&old,&backup},{MutationKind::Rename,&scratch,&old},
                                {MutationKind::Remove,&backup},{MutationKind::Remove,&marker}};
        PreparedAppend tx{};OK(v.prepareMutations(steps,4,17,tx));
        if(!phase)std::_Exit(77); // abrupt death before publishing any header
        realSync=device.sync;crashAt=phase;crashSyncs=0;device.sync=crashSync;
        OK(v.finishAppend(tx,17,true));OK(v.sync());CHECK(false);
    }
    absent(f,backup);
    if(phase<2){verify(f,old,"old");verify(f,scratch,"new");verify(f,marker,"journal");}
    else{verify(f,old,"new");absent(f,scratch);absent(f,marker);}
    CHECK(!f.recoveryPending(drive));OK(f.create(backup,"after",5));pair.close();
}
static void metadataCrash(char drive,unsigned phase,const char* operation,bool write){
    Pair pair;pair.open(false,false);
    auto& f=pair.files;auto& volume=drive=='C'?pair.a:pair.b;
    auto& device=drive=='C'?pair.c.device:pair.d.device;
    const std::string root=std::string(1,drive)+":/";
    const auto left=path(root+"Left parent"),right=path(root+"Right parent");
    const auto old=path(root+"Left parent/Long folder"),next=path(root+"Right parent/Moved folder");
    const auto oldChild=path(root+"Left parent/Long folder/Child.txt");
    const auto newChild=path(root+"Right parent/Moved folder/Child.txt");
    const auto victim=path(root+"Left parent/Long file.txt");
    const auto created=path(root+"Right parent/New folder");
    const std::string bytes(8193,'v');
    const bool rename=!strcmp(operation,"rename"),mkdir=!strcmp(operation,"mkdir");
    if(write){
        OK(f.mkdir(left));OK(f.mkdir(right));OK(f.mkdir(old));
        OK(f.create(oldChild,"child",5));OK(f.create(victim,bytes.data(),bytes.size()));OK(volume.sync());
        realSync=device.sync;crashAt=phase;crashSyncs=0;device.sync=crashSync;
        if(rename)OK(f.rename(old,next));
        else if(mkdir)OK(f.mkdir(created));
        else OK(f.remove(victim));
        CHECK(block_metadata_pending(drive-'C'));OK(volume.sync());CHECK(false);
    }
    // FatFs staging sync; seal staging sync; durable commit; home sync; clear.
    const bool committed=phase>=3;
    Entry entry{};
    if(rename&&committed){absent(f,old);verify(f,newChild,"child");}
    else{absent(f,next);verify(f,oldChild,"child");}
    if(mkdir&&committed){OK(f.stat(created,entry));CHECK(entry.directory);}
    else absent(f,created);
    if(!rename&&!mkdir&&committed)absent(f,victim);else verify(f,victim,bytes);
    OK(f.create(path(root+"After recovery.txt"),"ok",2));
    verify(f,path(root+"After recovery.txt"),"ok");
    pair.close();
    std::printf("PASS WAL2 %c %s durable boundary %u\n",drive,operation,phase);
}
static void crashTest(char drive,unsigned phase,bool write,bool create,bool copy) {
    Pair pair;pair.open(false,false);
    auto& f=pair.files;auto& device=drive=='C'?pair.c.device:pair.d.device;
    const std::string root=std::string(1,drive)+":/";
    const auto doc=path(root+"Crash.txt"),sentinel=path(root+"OS000000.TMP"),marker=path(root+"OSRECV.JRN");
    if(write){
        OK(f.create(sentinel,"unrelated",9));
        FileVersion old{},next{};
        if(!create)OK(f.saveVersion(doc,"old",3,nullptr,old));
        const auto source=path(root+"Source.txt");
        if(copy)OK(f.create(source,"new",3));
        realSync=device.sync;crashAt=phase;crashSyncs=0;device.sync=crashSync;
        if(copy)OK(f.copy(source,doc,Replace::yes));
        else OK(f.saveVersion(doc,"new",3,create?nullptr:&old,next));
        CHECK(false); // the requested durable crash boundary must be reached
    }
    CHECK(!f.recoveryPending(drive));absent(f,marker);verify(f,sentinel,"unrelated");
    // Old -> backup happens at sync 5; new -> target at sync 7.
    // For an exclusive creation, new -> target happens at sync 5.
    if(create && phase<5)absent(f,doc);
    else verify(f,doc,phase<(create?5u:7u)?"old":"new");
    if(copy)verify(f,path(root+"Source.txt"),"new");
    std::vector<Entry> entries;OK(f.list(path(root),collect,&entries));
    for(const auto& e:entries)if(!strcmp(e.name,"OS000000.TMP"))continue;
        else CHECK(!strstr(e.name,".TMP") && !strstr(e.name,".BAK") && strncmp(e.name,"OSJ",3));
    std::printf("RECOVER %c: %s sync=%u verified\n",drive,create?"create":copy?"copy":"replace",phase);
    pair.close();
}
static void schedulerDiskTest(bool write){
    Pair pair;pair.open(false,false);
    std::string bytes(16*1024*1024,'\0');
    for(size_t i=0;i<bytes.size();++i)bytes[i]=char((i*37u)^(i>>13));
    const auto src=path("C:/stress.bin"),dst=path("D:/stress.bin");
    if(write)OK(pair.files.create(src,bytes.data(),bytes.size()));
    else {verify(pair.files,src,bytes);verify(pair.files,dst,bytes);absent(pair.files,path("D:/OSRECV.JRN"));}
    pair.close();
}
static void largeEditorTest(bool write){
    Pair pair;pair.open(false,false);
    std::string bytes;
    for(unsigned n=0;n<2048;++n)bytes+="0123456789 abcdefghijklmnopqrstuvwxyz ABCDEFGHIJKLMNOPQRSTUVWXYZ \xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd1\x96\xd1\x82\n";
    const auto file=path("C:/large-editor.txt");
    if(write)OK(pair.files.create(file,bytes.data(),bytes.size()));
    else {bytes+="x";verify(pair.files,file,bytes);}
    pair.close();
}
static void fileOperationsTest(bool write){
    Pair pair;pair.open(false,false);auto& f=pair.files;
    std::string bytes(3*size_t(TransferQuantum)+37,'\0');
    for(size_t i=0;i<bytes.size();++i)bytes[i]=char(i*37u+(i>>8));
    const auto a=path("C:/ops-source.bin"),b=path("D:/ops-copy.bin"),c=path("C:/ops-move.bin"),d=path("D:/ops-moved.bin");
    if(write){
        OK(f.create(a,bytes.data(),bytes.size()));OK(f.create(c,bytes.data(),bytes.size()));
        TransferState x{},y{};
        OK(f.fileTransfer(a,b,TransferPhase::Begin,false,false,x));
        OK(f.fileTransfer(c,d,TransferPhase::Begin,true,false,y));
        CHECK(strcmp(x.temporary,y.temporary) && x.total==bytes.size() && !x.done);
        absent(f,b);absent(f,d);
        OK(f.fileTransfer(a,b,TransferPhase::Step,false,false,x));
        OK(f.fileTransfer(c,d,TransferPhase::Step,true,false,y));
        const auto quantum=pair.b.privateAppendSupported()?FileSize(TransferPrivateQuantum):TransferQuantum;
        CHECK(x.done==quantum && y.done==quantum);
        const auto temp=path(std::string("D:/")+y.temporary);
        EXPECT(f.remove(temp),Error::denied);EXPECT(f.save(temp,"bad",3),Error::denied);
        OK(f.fileTransfer(c,d,TransferPhase::Abort,true,false,y));absent(f,temp);absent(f,d);verify(f,c,bytes);
        while(x.done<x.total)OK(f.fileTransfer(a,b,TransferPhase::Step,false,false,x));
        OK(f.fileTransfer(a,b,TransferPhase::Commit,false,false,x));CHECK(x.committed);verify(f,a,bytes);verify(f,b,bytes);
        y={};OK(f.fileTransfer(c,d,TransferPhase::Begin,true,false,y));
        while(y.done<y.total)OK(f.fileTransfer(c,d,TransferPhase::Step,true,false,y));
        OK(f.fileTransfer(c,d,TransferPhase::Commit,true,false,y));CHECK(y.committed);absent(f,c);verify(f,d,bytes);
        x={};EXPECT(f.fileTransfer(a,b,TransferPhase::Begin,false,false,x),Error::exists);
        OK(f.save(b,"third party",11));EXPECT(f.fileTransfer(a,b,TransferPhase::Begin,false,true,x),Error::conflict);verify(f,b,"third party");
        x={};
        EXPECT(f.fileTransfer(a,a,TransferPhase::Begin,true,true,x),Error::invalid);
        OK(f.fileTransfer(a,b,TransferPhase::Begin,false,true,x));
        while(x.done<x.total)OK(f.fileTransfer(a,b,TransferPhase::Step,false,true,x));
        OK(f.save(b,"newer",5));EXPECT(f.fileTransfer(a,b,TransferPhase::Commit,false,true,x),Error::conflict);
        OK(f.fileTransfer(a,b,TransferPhase::Abort,false,true,x));verify(f,b,"newer");
        x={};OK(f.fileTransfer(a,b,TransferPhase::Begin,true,true,x));
        while(x.done<x.total)OK(f.fileTransfer(a,b,TransferPhase::Step,true,true,x));
        OK(f.save(a,"changed",7));EXPECT(f.fileTransfer(a,b,TransferPhase::Commit,true,true,x),Error::conflict);
        OK(f.fileTransfer(a,b,TransferPhase::Abort,true,true,x));verify(f,a,"changed");verify(f,b,"newer");
        x={};OK(f.fileTransfer(a,b,TransferPhase::Begin,false,true,x));
        OK(f.fileTransfer(a,b,TransferPhase::Step,false,true,x));OK(f.fileTransfer(a,b,TransferPhase::Commit,false,true,x));
        CHECK(x.committed);verify(f,b,"changed");
        x={};EXPECT(f.fileTransfer(path("C:/"),b,TransferPhase::Begin,false,true,x),Error::denied);
        // Reusing a drive letter after detach must not let an old phased copy
        // mutate or delete a temporary file on the new mount.
        x={};OK(f.fileTransfer(a,b,TransferPhase::Begin,false,true,x));
        OK(f.detach(b.drive()));
        CHECK(f.removableMask()==0);
        OK(f.mount(b.drive(),pair.b,true));
        CHECK(f.removableMask()==(1u<<(b.drive()-'A')));
        EXPECT(f.fileTransfer(a,b,TransferPhase::Step,false,true,x),Error::conflict);
        EXPECT(f.fileTransfer(a,b,TransferPhase::Abort,false,true,x),Error::conflict);
        // Clean the known test fixture's orphan (the normal recovery path for
        // a disconnected in-flight transfer; never remove it on a new disk).
        Path orphan,parent;OK(b.child("..",parent));OK(parent.child(x.temporary,orphan));
        // Reserved staging names cannot be removed via Files::remove.
        OK(pair.b.remove(orphan));
        x={};
        // Directory cleanup is type-checked and non-recursive under the
        // storage lock: never remove a file which replaced a planned folder.
        const auto srcDir=path("C:/FO-EMPTY"),dstDir=path("D:/FO-EMPTY");
        OK(f.mkdir(srcDir));OK(f.mkdir(dstDir));
        OK(f.create(path("C:/FO-EMPTY/NEW.TXT"),"new",3));
        CHECK(f.fileTransfer(srcDir,dstDir,TransferPhase::RemoveEmptyDir,true,false,x)!=Error::ok);
        verify(f,path("C:/FO-EMPTY/NEW.TXT"),"new");
        EXPECT(f.fileTransfer(a,dstDir,TransferPhase::RemoveEmptyDir,true,false,x),Error::denied);verify(f,a,"changed");
        OK(f.remove(path("C:/FO-EMPTY/NEW.TXT")));
        OK(f.fileTransfer(srcDir,dstDir,TransferPhase::RemoveEmptyDir,true,false,x));absent(f,srcDir);
        OK(f.remove(dstDir));
        // Verify named FatFs volume IDs beyond the original 0-9 range.
        OK(f.unmount('D'));block_detach(1);
        CHECK(!block_bind(23,&pair.d.device));FatVolume z(23);
        OK(f.mount('Z',z));verify(f,path("Z:/ops-copy.bin"),"changed");
        OK(f.unmount('Z'));block_detach(23);
        CHECK(!block_bind(1,&pair.d.device));OK(f.mount('D',pair.b));
    }else{verify(f,a,"changed");verify(f,b,"changed");absent(f,c);verify(f,d,bytes);}
    for(char drive:std::string("CD")){std::vector<Entry> entries;OK(f.list(path(std::string(1,drive)+":/"),collect,&entries));
        for(const auto& en:entries)CHECK(!strstr(en.name,".TMP") && !strstr(en.name,".BAK") && strcmp(en.name,"OSRECV.JRN") && strncmp(en.name,"OSJ",3));}
    pair.close();
}
static void fileOperationsCrash(char drive,unsigned phase,bool write,bool sourceCrash){
    Pair pair;pair.open(false,false);auto& f=pair.files;
    const char from=drive=='C'?'D':'C';
    auto a=path(std::string(1,from)+":/FOMOVE.BIN"),b=path(std::string(1,drive)+":/FORESULT.BIN");
    std::string bytes(2*size_t(TransferQuantum)+41,'a');for(size_t i=0;i<bytes.size();++i)bytes[i]=char(i*17u+(i>>7));
    if(write){
        OK(f.create(a,bytes.data(),bytes.size()));OK(f.create(b,"old",3));
        TransferState state{};OK(f.fileTransfer(a,b,TransferPhase::Begin,true,true,state));
        while(state.done<state.total)OK(f.fileTransfer(a,b,TransferPhase::Step,true,true,state));
        if(!phase){std::puts("CRASH before publication");std::fflush(stdout);std::_Exit(77);}
        auto& device=(sourceCrash?from:drive)=='C'?pair.c.device:pair.d.device;
        realSync=device.sync;crashAt=phase;crashSyncs=0;device.sync=crashSync;
        OK(f.fileTransfer(a,b,TransferPhase::Commit,true,true,state));CHECK(false);
    }
    CHECK(!f.recoveryPending('C') && !f.recoveryPending('D'));
    absent(f,path(std::string(1,drive)+":/OSRECV.JRN"));
    Entry src{},dst{};auto se=f.stat(a,src);OK(f.stat(b,dst));
    if(sourceCrash){verify(f,b,bytes);if(se==Error::ok)verify(f,a,bytes);else CHECK(se==Error::notFound);}
    else {CHECK(se==Error::ok);verify(f,a,bytes);if(dst.size==3)verify(f,b,"old");else verify(f,b,bytes);}
    std::vector<Entry> list;OK(f.list(path(std::string(1,drive)+":/"),collect,&list));
    unsigned scratch=0;for(const auto& en:list){CHECK(!strstr(en.name,".BAK"));if(strstr(en.name,".TMP"))++scratch;}
    // A crash before the journal leaves only a reserved staging file; neither
    // the original nor the destination was modified. Publication crashes must
    // be recovered by the existing durable journal with no scratch remaining.
    CHECK(scratch==(!phase?1u:0u));if(!phase)verify(f,b,"old");
    std::printf("PASS staged move crash drive=%c phase=%u sourceCrash=%u\n",drive,phase,sourceCrash);pair.close();
}
// Two simultaneously durable replacement records on one volume. Test the
// path lock, independent commits, cancellation and crash recovery together.
static void multiJournalTest(char drive,unsigned phase,bool write){
    Pair pair;pair.open(false,false);auto& f=pair.files;
    const std::string root=std::string(1,drive)+":/";
    auto dir=path(root+"Long directory"),a=path(root+"Long directory/First document.txt");
    auto b=path(root+"Long directory/Second document.txt"),other=path(root+"Long directory/Unrelated.txt");
    const std::string first(CopyBuffer+17,'a'),second(CopyBuffer+31,'b');
    if(write){
        OK(f.mkdir(dir));OK(f.create(a,"old-a",5));OK(f.create(b,"old-b",5));
        SaveTransaction x{},y{},blocked{};
        OK(f.beginSave(a,first.data(),first.size(),x));
        OK(f.beginSave(b,second.data(),second.size(),y));
        CHECK(strcmp(x.marker.text(),y.marker.text())&&strcmp(x.temporary.text(),y.temporary.text()));
        auto alias=path(root+"LONG DIRECTORY/FIRST DOCUMENT.TXT");
        EXPECT(f.beginSave(alias,first.data(),first.size(),blocked),Error::busy);
        EXPECT(f.save(alias,"bad",3),Error::busy);EXPECT(f.remove(alias),Error::busy);
        EXPECT(f.rename(dir,path(root+"Moved")),Error::busy);
        if(drive=='C'){
            const auto shortDir=path(root+"LONGDI~1");
            Entry entry{};OK(f.stat(shortDir,entry));CHECK(entry.directory);
            EXPECT(f.rename(shortDir,path(root+"Moved")),Error::busy);
            const auto shortFile=path(root+"LONGDI~1/FIRSTD~1.TXT");
            OK(f.stat(shortFile,entry));EXPECT(f.remove(shortFile),Error::busy);
        }
        EXPECT(f.remove(x.temporary),Error::denied);
        EXPECT(f.rename(other,x.marker),Error::denied);
        OK(f.create(other,"unrelated",9));
        if(phase==99){
            FileVersion previous{},next{},wrong{};
            EXPECT(f.beginSave(other,first.data(),first.size(),blocked,&wrong),Error::conflict);
            OK(f.version(other,previous));OK(f.saveVersion(other,"unrelated",9,&previous,next));
            const auto extra=path(root+"Long directory/Transfer.txt");
            TransferState state{};OK(f.fileTransfer(other,extra,TransferPhase::Begin,false,false,state));
            OK(f.fileTransfer(other,extra,TransferPhase::Step,false,false,state));
            OK(f.fileTransfer(other,extra,TransferPhase::Commit,false,false,state));
            verify(f,extra,"unrelated");OK(f.remove(extra));
        }
        OK(f.stepSave(x,first.data(),CopyBuffer));OK(f.stepSave(y,second.data(),CopyBuffer));
        verify(f,a,"old-a");verify(f,b,"old-b");
        OK(f.stepSave(x,first.data()+CopyBuffer,17));
        if(phase==99){OK(f.commitSave(x));OK(f.stepSave(y,second.data()+CopyBuffer,31));OK(f.commitSave(y));}
        else if(phase==98){OK(f.commitSave(x));OK(f.abortSave(y));}
        else if(phase==97){
            // A failed unrelated legacy publication must quarantine both live
            // journal transactions rather than allowing a second mutation.
            auto& raw=drive=='C'?pair.a:pair.b;const auto bad=path(root+"OSRECV.JRN");
            FileHandle h;OK(raw.createNew(h,bad));OK(raw.write(h,"bad",3));OK(raw.closeWrite(h));
            EXPECT(f.commitSave(x),Error::recovery);EXPECT(f.abortSave(y),Error::recovery);
            CHECK(f.recoveryPending(drive));Entry info{};OK(f.stat(x.marker,info));OK(f.stat(y.marker,info));
            verify(f,a,"old-a");verify(f,b,"old-b");
            // Remove the deliberately injected malformed fixture only, then
            // remount so the real OSJ recovery path resolves both saves.
            OK(raw.remove(bad));OK(raw.sync());OK(f.unmount(drive));OK(f.mount(drive,raw));
        }
        else if(!phase){std::_Exit(77);}
        else {
            auto& dev=drive=='C'?pair.c.device:pair.d.device;
            realSync=dev.sync;crashAt=phase;crashSyncs=0;dev.sync=crashSync;
            OK(f.commitSave(x));CHECK(false);
        }
    }
    CHECK(!f.recoveryPending(drive));
    verify(f,a,phase>=4&&phase!=97?first:"old-a");verify(f,b,phase==99?second:"old-b");verify(f,other,"unrelated");
    std::vector<Entry> entries;OK(f.list(path(root),collect,&entries));
    for(const auto& en:entries)CHECK(strncmp(en.name,"OSJ",3));
    entries.clear();OK(f.list(dir,collect,&entries));
    CHECK(entries.size()==3);for(const auto& en:entries)CHECK(strncmp(en.name,"OSJ",3));
    OK(f.save(a,"after",5));verify(f,a,"after");
    // For non-crash runs the verifier is a separate fresh fixture.
    pair.close();
}
int main(int argc, char** argv) {
    if(argc==5&&!strcmp(argv[1],"mutation-crash")){
        mutationCrash(argv[2][0],unsigned(std::atoi(argv[3])),!strcmp(argv[4],"write"));return 0;
    }
    if(argc==6&&!strcmp(argv[1],"metadata-crash")){
        metadataCrash(argv[2][0],unsigned(std::atoi(argv[3])),argv[4],!strcmp(argv[5],"write"));return 0;
    }
    if(argc==5&&!strcmp(argv[1],"multi-journal")){
        multiJournalTest(argv[2][0],unsigned(std::atoi(argv[3])),!strcmp(argv[4],"write"));return 0;
    }
    if(argc==6 && !strcmp(argv[1],"fileops-crash")){
        fileOperationsCrash(argv[2][0],unsigned(std::atoi(argv[3])),!strcmp(argv[4],"write"),!strcmp(argv[5],"source"));return 0;
    }
    if(argc==6 && !strcmp(argv[1],"crash")) {
        crashTest(argv[2][0],unsigned(std::atoi(argv[3])),!strcmp(argv[4],"write"),!strcmp(argv[5],"new"),!strcmp(argv[5],"copy"));
        return 0;
    }
    if (argc==3 && (!strcmp(argv[1],"system") || !strcmp(argv[1],"system-export"))) {
        systemTest(argv[2],!strcmp(argv[1],"system-export"));
        std::puts("PASS system files");
        return 0;
    }
    if (argc!=2) return 2;
    std::string mode = argv[1];
    if (mode=="unit") unit();
    else if (mode=="display") displayTests();
    else if (mode=="context-menu") contextMenuTests();
    else if (mode=="gui") graphicsTest();
    else if (mode=="browser") browserTest();
    else if (mode=="desktop") desktopTest();
    else if (mode=="modules") moduleTests();
    else if (mode=="conio") conioTest();
    else if (mode=="tui") tuiTest();
    else if (mode=="session-write" || mode=="session-verify") sessionTest(mode=="session-write");
    else if (mode=="deadline") deadlineTest();
    else if(mode=="fileops-write" || mode=="fileops-verify")fileOperationsTest(mode=="fileops-write");
    else if (mode=="scheduler-disk-write" || mode=="scheduler-disk-verify") schedulerDiskTest(mode=="scheduler-disk-write");
    else if(mode=="large-editor-write" || mode=="large-editor-verify")largeEditorTest(mode=="large-editor-write"); else if (mode=="vm-editor") editorReadback();
    else if (mode=="fault-write" || mode=="fault-verify") faultTest(mode=="fault-write");
    else if (mode=="version-write" || mode=="version-verify") versionTest(mode=="version-write");
    else if (mode=="metadata-locks-write" || mode=="metadata-locks-verify") metadataLocksTest(mode=="metadata-locks-write");
    else if (mode=="transactional-fat-write" || mode=="transactional-fat-verify") transactionalFatTest(mode=="transactional-fat-write");
    else if (mode=="mutation-write" || mode=="mutation-verify") mutationTest(mode=="mutation-write");
    else if (mode=="case-write" || mode=="case-verify") casingTest(mode=="case-write");
    else if (mode=="pair-write" || mode=="pair-verify") pairTest(mode=="pair-write");
    else if (mode=="legacy-write" || mode=="legacy-verify") legacyTest(mode=="legacy-write");
    else if (mode=="vm-forward" || mode=="vm-reverse") guestTest(mode=="vm-reverse");
    else return 2;
    std::printf("PASS %s\n",argv[1]);
}



