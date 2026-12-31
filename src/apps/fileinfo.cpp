#include "apps/user_api.hpp"
#include "fs/files.hpp"
#include <string.h>

// A normal independent read-only utility; no UI, kernel pointers or shared
// Session. The argument is a NUL-terminated UTF-8 absolute path.
extern "C" void app_main(unsigned) {
    using namespace os;
    using namespace os::user;
    if (invoke(Call::Version)!=Abi || invoke(Call::Capabilities)!=(Basic|ReadFiles)) {
        log("FILEINFO ABI ERROR\r\n"); user::exit(1);
    }
    char path[AppMaxArguments]{};
    const auto n=appArguments(path,sizeof path);
    const char* input=n?path:"C:\\HELLO.TXT";
    if (n>sizeof path || (n && path[n-1])) { log("FILEINFO BAD ARGUMENT\r\n"); user::exit(uint32_t(Error::invalid)); }
    for (unsigned i=0;i+1<n;++i) if (!path[i]) { log("FILEINFO BAD ARGUMENT\r\n"); user::exit(uint32_t(Error::invalid)); }
    // Deterministic diagnostic fixture: concurrent readers must never see a torn file.
    if(n>9 && !memcmp(path,"--verify ",9)){
        auto* data=static_cast<uint8_t*>(allocate(MaxTransfer));
        if(!data)user::exit(1);
        bool ok=true;input=path+9;
        for(unsigned round=0;round<32&&ok;++round){
            uint32_t got=0;const ReadRequest r{address(input),address(data),MaxTransfer,address(&got),0,0};
            ok=invoke(Call::FileRead,address(&r))==Ok&&got==MaxTransfer;
            for(unsigned i=0;i<got&&ok;++i)ok=data[i]==uint8_t(i*13u+(i>>8));
        }
        release(data);log(ok?"FILEINFO VERIFY PASS\r\n":"FILEINFO VERIFY ERROR\r\n");user::exit(ok?Ok:1);
    }
    FileInfo file{};
    const StatRequest r{address(input),address(&file)};
    const auto rc=invoke(Call::FileStat,address(&r));
    if (rc!=Ok) { log("FILEINFO NOT AVAILABLE\r\n"); user::exit(rc); }
    char size[]="FILEINFO SIZE 0x0000000000000000\r\n";
    // IA-32 is little-endian; use byte nibbles, avoiding a 64-bit variable shift helper.
    const auto* bytes=reinterpret_cast<const uint8_t*>(&file.size);
    for (unsigned i=0;i<8;++i) {
        size[31-2*i]="0123456789ABCDEF"[bytes[i]&15];
        size[30-2*i]="0123456789ABCDEF"[bytes[i]>>4];
    }
    log(size);
    log("FILEINFO OK\r\n");
    user::exit(Ok);
}
