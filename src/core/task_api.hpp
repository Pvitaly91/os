#pragma once
#include "core/identity.hpp"
#include "core/memory_api.h"

namespace os::app {
enum class Action : uint32_t { Files, Edit, Shell, Settings, Shutdown, Rejected, Text, Home, Launch };
enum class TaskState : uint8_t { Ready, Running, WaitingChild, WaitingInput, Exited, Sleeping, WaitingIpc, WaitingSync, WaitingApp, WaitingWindow, WaitingPanel, WaitingDisplay, WaitingWm, WaitingStorage, WaitingDisk, WaitingFiles, RunningRemote };
constexpr unsigned MaxTasks=64;
struct TaskInfo {
    uint32_t id, parent;
    module::Id program;
    uint32_t stackBytes, dispatches, preemptions;
    uint32_t addressSpace; // physical page-directory address (CR3 on x86)
    TaskState state;
    bool background;
    uint8_t privilege; // 0 (legacy trusted) or 3 (user mode)
    bool windowed; // independent GUI task, not on foreground chain
    uint32_t cpuTicks,ramKiB,flags; // populated by the monitor snapshot
};
enum TaskFlags : uint32_t { TaskSystem=1, TaskEndable=2, TaskEnding=4 };
struct TaskTotals {uint32_t ticks,busyTicks,totalKiB,freeKiB;};
struct TaskApi {
    uint32_t (*current)();
    unsigned (*list)(TaskInfo* out,unsigned capacity);
    Action (*launchAndWait)(Action child);
    // Starts an independent, registered background program.
    bool (*startBackground)(module::Id program);
    bool (*startWindow)(); // launch selected document with a copied session
    void (*waitWindow)();
    unsigned (*snapshot)(TaskInfo*,unsigned,TaskTotals&);
    uint32_t (*terminate)(uint32_t pid);
    bool (*monitor)(bool enabled);
    uint32_t (*windowOwner)(); // effective window identity for hosted clients
};
// Background programs have their own images, stacks and memory ownership.
// They may not use foreground console, GUI or filesystem services.
// yield/sleep return false when the program must finish and release resources.
// sleep uses PIT ticks (100 Hz on x86), and zero is equivalent to yield.
struct BackgroundApi {
    uint32_t (*current)();
    const OsMemory* memory;
    bool (*yield)();
    bool (*sleep)(uint32_t ticks);
    void (*log)(const char*);
    uint32_t (*ticks)(); // nonblocking clock read, does not yield
    bool (*stopRequested)(); // nonblocking shutdown check
    unsigned fpMode; // 0: unavailable, 1: x87/MMX, 2: x87/MMX/SSE
};
using BackgroundMain=void (*)(const BackgroundApi*); // user-local API adapter
using UserMain=void (*)(unsigned fpMode);
}
