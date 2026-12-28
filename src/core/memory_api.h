#pragma once
#include <stdint.h>

// Statistics cover the managed physical pool, in KiB. No heap/CRT
// objects cross the interface. Each returned block has a page-aligned base.
typedef struct {
    uint32_t totalKiB,freeKiB,largestKiB,peakKiB,blocks;
} MemoryStats;
// Additive diagnostic wire record: counts are physical pages (4 KiB).
// ownerPages indexes: Image, Application, Display, Kernel, Stack,
// PageTable, Shared, Library, task-private. No shared page counted twice.
typedef struct {
    uint32_t managedPages,freePages,reservedPages,metadataBytes,freeExtents,largestPages;
    uint32_t allocations,failedAllocations,searchSteps,ownerPages[9];
} MemoryDetails;
typedef struct {
    void* (*allocate)(uint32_t bytes); // zeroed, or NULL on failure
    int (*release)(void* base);        // only an exact live base owned by the caller
    void (*stats)(MemoryStats*);
} OsMemory;
