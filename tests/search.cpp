#include "core/file_search_cursor.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
using namespace os;
using namespace os::user;
#define CHECK(v) do{if(!(v)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#v);return 1;}}while(0)
struct Mock {
    std::map<std::string,std::vector<FileDetails>> folders;
    std::map<std::string,FileDetails> entries;
    unsigned allocations{},revision=1;bool failPage=false;
    void* allocate(size_t n){if(failPage&&n==sizeof(FileInfo)*MaxEntries)return nullptr;auto p=std::malloc(n);if(p)++allocations;return p;}
    void release(void* p){--allocations;std::free(p);}
    uint32_t drives(){return 12;}
    uint32_t watch(uint32_t old,uint32_t,FileWatchResult& r){r={revision,unsigned(old&&old!=revision)};return Ok;}
    uint32_t details(const Path& p,FileDetails& f){
        auto it=entries.find(p.text());if(it==entries.end())return uint32_t(Error::notFound);f=it->second;return Ok;}
    uint32_t list(const Path& p,uint32_t first,FileInfo* out,uint32_t capacity,ListResult& page){
        auto it=folders.find(p.text());if(it==folders.end())return Denied;auto& list=it->second;page.count=0;page.next=Invalid;
        while(first<list.size()&&page.count<capacity)out[page.count++]=list[first++].info;
        if(first<list.size())page.next=first;return Ok;}
    void add(const char* folder,const char* name,bool dir,uint64_t size,uint16_t date){
        FileDetails f{};std::strcpy(f.info.name,name);f.info.flags=dir?Directory:0;f.info.size=size;f.modified=uint32_t(date)<<16;
        Path p,child;Path::parse(folder,p);p.child(name,child);entries[child.text()]=f;folders[folder].push_back(f);
        if(dir)folders[child.text()]={};
    }
};
int main(){
    using namespace os::search;
    CHECK(nameMatches("A-HELLO.txt","hello")&&nameMatches("a-HELLO.txt","a*?.TXT")&&!nameMatches("a.txt","b*"));
    CHECK(nameMatches(u8"Привіт.TXT",u8"привіт")&&nameMatches(u8"Їжак.txt",u8"ї?ак.*"));
    CHECK(extensionMatches("photo.PNG",".png;jpg")&&extensionMatches("photo.JPG","png;jpg")&&!extensionMatches("photo.jpeg","jpg"));
    uint64_t n;CHECK(number("18446744073709551615",n)&&n==~uint64_t(0));CHECK(!number("18446744073709551616",n));
    uint16_t d,d2;CHECK(date("2024-02-29",d)&&date("2024-03-01",d2)&&d2>d&&!date("2025-02-29",d2)&&!date("2024-13-01",d2));
    Mock api;api.add("C:\\","HELLO.TXT",false,82,d);api.add("C:\\","nested",true,0,d);
    api.add("C:\\nested","SECOND.txt",false,100,d);api.add("C:\\nested","other.bin",false,100,d);
    api.add("D:\\","THIRD.TXT",false,90,d);api.add("D:\\","unreadable",true,0,d);api.folders.erase("D:\\unreadable");
    Filter q{};std::strcpy(q.extensions,"txt");q.minimum=85;q.from=d;q.through=d;
    Cursor<Mock> search(api);Path scope;CHECK(search.start(scope,q)==Ok);
    Result r{};std::vector<std::string> paths;unsigned steps=0;
    while(search.active()&&steps++<100)if(search.step(r)==Step::Match)paths.emplace_back(r.path.text());
    CHECK(!search.active()&&!search.error&&search.skipped==1&&paths.size()==2&&paths[0]=="C:\\nested\\SECOND.txt"&&paths[1]=="D:\\THIRD.TXT"&&!api.allocations);
    CHECK(search.start(scope,q)==Ok);search.step(r);search.cancel();CHECK(search.canceled&&!search.active()&&!api.allocations);
    CHECK(search.start(scope,q)==Ok);++api.revision;CHECK(search.step(r)==Step::Finished&&search.error==uint32_t(Error::conflict)&&!api.allocations);
    api.failPage=true;CHECK(Path::parse("C:\\nested",scope)==Error::ok);CHECK(search.start(scope,q)==Ok);
    steps=0;while(search.active()&&steps++<100)search.step(r);
    CHECK(search.matches==1&&!search.error&&!api.allocations);
    std::puts("PASS file search filters, recursive streaming, drives, partial results, cancel, invalidation, heap fallback");
}
