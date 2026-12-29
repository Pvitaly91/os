#include "core/clipboard_store.hpp"
#include "core/clipboard_api.hpp"
#include "core/tasks.hpp"
#include "core/user_policy.hpp"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"clipboard.cpp:%d %s\n",__LINE__,#x);std::exit(1);}}while(0)
using namespace os::clipboard;
using namespace os::user;
namespace {
unsigned live=0;
bool fail=false;
void* alloc(uint32_t bytes){if(fail)return nullptr;auto* p=std::malloc(bytes);if(p)++live;return p;}
int drop(void* p){std::free(p);--live;return 1;}
}
int main(){
    CHECK(validRequest({Protocol,WaitChange,1,0,0,MaxWaitTicks}));
    CHECK(!validRequest({Protocol,WaitChange,1,0,0,MaxWaitTicks+1}));
    CHECK(!validRequest({Protocol,WaitChange,0,0,0,10}));
    CHECK(validInfo({1,None,0,0,0}) && !validInfo({0,None,0,0,0}));
    CHECK(validInfo({2,Paths,Cut,10,2}) && !validInfo({2,Utf8,Cut,10,0}));
    {
        Store store(alloc,drop);
        CHECK(store.info().format==None && store.info().generation==1);
        char source[]=u8"Привіт 🌍\n";
        Request r{Protocol,Set,0,Utf8,Copy,sizeof source-1,0,1};
        CHECK(store.set(r,source)==Ok && live==1);
        auto generation=store.info().generation;
        memset(source,'x',sizeof source-1);
        char destination[64]{};
        CHECK(store.get(generation,destination,sizeof destination)==Ok && !strcmp(destination,u8"Привіт 🌍\n"));
        CHECK(store.get(generation,destination,1)==BadArgument && !strcmp(destination,u8"Привіт 🌍\n"));
        CHECK(store.clear(generation-1)==Stale);
        fail=true;
        CHECK(store.set(r,source)==OutOfMemory && store.info().generation==generation && live==1);
        fail=false;
        const unsigned char malformed[]={0xed,0xa0,0x80};
        r.bytes=sizeof malformed;
        CHECK(store.set(r,malformed)==BadArgument && store.info().generation==generation && live==1);
        const char embedded[]={'a',0,'b'};
        CHECK(store.set(r,embedded)==BadArgument);
        const char paths[]=u8"C:\\Folder\\Привіт.txt\0D:\\Photos\0";
        r={Protocol,Set,generation,Paths,Cut,sizeof paths-1,2,1};
        CHECK(store.set(r,paths)==Ok && live==2 && store.info().items==2 && store.info().intent==Cut);
        CHECK(store.get(generation,destination,sizeof destination)==Stale && store.clear(generation)==Stale);
        generation=store.info().generation;
        CHECK(store.get(generation,destination,sizeof destination)==Ok && !memcmp(paths,destination,sizeof paths-1));
        r.items=1;r.expected=0;
        CHECK(store.set(r,paths)==BadArgument && store.info().generation==generation);
        const char traversal[]="C:\\folder\\..\\target";
        r.bytes=sizeof traversal;
        CHECK(store.set(r,traversal)==BadArgument);
        r.bytes=MaxBytes+1;
        CHECK(store.set(r,traversal)==BadArgument);
        CHECK(store.clear(generation)==Ok && live==1 && store.info().format==None);
        CHECK(store.get(store.info().generation,destination,sizeof destination)==Empty);
        HistoryCatalog catalog{};store.list(catalog);CHECK(catalog.count==1&&catalog.rows[0].info.format==Utf8&&catalog.rows[0].info.intent==Copy);
        CHECK(store.restore(generation,catalog.rows[0].info.generation)==Stale);
        CHECK(store.restore(store.info().generation,catalog.rows[0].info.generation)==Ok&&store.info().format==Utf8);
        CHECK(store.restore(store.info().generation,catalog.rows[0].info.generation)==Stale);
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"x")==Ok);
        CHECK(store.clearHistory(store.info().generation)==Ok&&live==1);
    }
    CHECK(live==0);
    {
        Store store(alloc,drop);const uint8_t png[]={137,80,78,71,13,10,26,10};
        CHECK(store.set({Protocol,Set,0,Png,Copy,sizeof png,0,1},png)==Ok);
        CHECK(store.set({Protocol,Set,0,Jpeg,Copy,sizeof png,0,1},png)==BadArgument);
        const uint8_t jpeg[]={0xff,0xd8,0xff,0xd9};uint8_t bmp[14]={'B','M'};
        const char rtf[]="{\\rtf1 test}";
        CHECK(store.set({Protocol,Set,0,Jpeg,Copy,sizeof jpeg,0,1},jpeg)==Ok);
        CHECK(store.set({Protocol,Set,0,Bmp,Copy,sizeof bmp,0,1},bmp)==Ok);
        CHECK(store.set({Protocol,Set,0,Rtf,Copy,sizeof rtf-1,0,1},rtf)==Ok);
        CHECK(store.set({Protocol,Set,0,Bmp,Copy,2,0,1},bmp)==BadArgument);
        CHECK(store.set({Protocol,Set,0,99,Copy,1,0,1},"x")==BadArgument);
        const uint8_t bin[]={0,0xff,3};CHECK(store.set({Protocol,Set,0,Binary,Copy,sizeof bin,0,1},bin)==Ok);
        uint8_t out[64]{};CHECK(store.get(store.info().generation,out,sizeof out)==Ok&&!memcmp(out,bin,sizeof bin));
        CHECK(store.set({Protocol,Set,0,Html,Copy,8,0,1},"<b>x</b>")==Ok);
        for(unsigned i=0;i<HistoryLimit+4;++i){char c=char('a'+i);CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},&c)==Ok);}
        HistoryCatalog rows{};store.list(rows);CHECK(rows.count==HistoryLimit&&live==HistoryLimit+1);
        const auto id=rows.rows[0].info.generation;const auto before=store.info().generation;
        CHECK(store.restore(before,id)==Ok&&store.info().generation==before+1&&store.get(before+1,out,sizeof out)==Ok&&out[0]=='a'+HistoryLimit+2);
        auto* large=static_cast<char*>(std::malloc(HistoryBytes));memset(large,'a',HistoryBytes);
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,HistoryBytes,0,1},large)==Ok);
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"x")==Ok);store.list(rows);
        CHECK(rows.count==1&&rows.rows[0].info.bytes==HistoryBytes);std::free(large);
        CHECK(store.clearHistory(store.info().generation)==Ok&&live==1);
    }
    CHECK(live==0);
    {
        Store store(alloc,drop);HistoryCatalog rows{};
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"a")==Ok);
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"b")==Ok);
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"a")==Ok);
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"c")==Ok);
        store.list(rows);CHECK(rows.count==2&&rows.rows[0].preview[0]=='a');
        auto generation=store.info().generation;fail=true;
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"d")==OutOfMemory);
        fail=false;store.list(rows);CHECK(rows.count==2&&store.info().generation==generation);
        auto* large=static_cast<uint8_t*>(std::malloc(HistoryBytes+1));CHECK(large);memset(large,0,HistoryBytes+1);
        CHECK(store.set({Protocol,Set,0,Binary,Copy,HistoryBytes+1,0,1},large)==Ok);
        CHECK(store.set({Protocol,Set,0,Utf8,Copy,1,0,1},"d")==Ok);
        store.list(rows);CHECK(rows.count==3);
        for(unsigned i=0;i<rows.count;++i)CHECK(rows.rows[i].info.bytes<=HistoryBytes);
        std::free(large);
        CHECK(store.clearHistory(generation)==Stale);
    }
    CHECK(live==0);
    using os::module::Id;
    os::task::Table tasks;
    CHECK(!os::module::independentProgram(Id::Clipboard) && !os::module::foregroundProgram(Id::Clipboard));
    CHECK(tasks.create(Id::Clipboard,8192,true,0x100000,0)==os::task::None);
    CHECK(tasks.create(Id::Clipboard,8192)==os::task::None);
    CHECK(tasks.create(Id::Clipboard,8192,true,0x100000,3)!=os::task::None);
    CHECK(tasks.create(Id::Clipboard,8192,true,0x200000,3)==os::task::None);
    std::puts("PASS clipboard validation, snapshot, generation, OOM preservation and singleton");
}
