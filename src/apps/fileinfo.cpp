#include "apps/user_api.hpp"
#include "fs/files.hpp"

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
