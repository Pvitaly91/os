#pragma once
#include "storage/block.h"

namespace os::partition {
// Driver-independent, read-only discovery. A slice never exposes the table
// or neighbouring partitions to a filesystem driver.
constexpr unsigned MaxPartitions=128;
enum class Scheme : uint8_t { None, Superfloppy, Mbr, Gpt };
enum class Result : uint8_t { Ok, NoTable, Invalid, Io, Unsupported };
enum class Kind : uint8_t { Other, Data, Efi, Extended };
struct Entry {
    Sector first,count;
    uint32_t number;
    Kind kind;
    uint8_t mbrType;
    bool readOnly;
    uint8_t guid[16]; // unique GPT partition GUID; zero for MBR/SFD
};
struct Table {
    Scheme scheme;
    bool backup;
    unsigned count;
    Entry entries[MaxPartitions];
};
// Device must already be initialized. No writes, including GPT repair.
Result scan(BlockDevice&,Table&);
bool fatVolume(BlockDevice&,const Entry&);
const char* name(Scheme);
}
