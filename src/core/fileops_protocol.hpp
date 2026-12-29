#pragma once
#include "core/user_calls.hpp"

namespace os::fileops {
constexpr char Endpoint[]="os.fileops",TransferUiEndpoint[]="os.transferui",TransferNotice[]="Open file transfer manager";
constexpr uint32_t Protocol=1,RequestType=0x464f5001,ReplyType=0x464f5002;
enum Command : uint32_t { Submit=1, Query, List, Pause, Resume, Cancel, Replace, Skip, Forget, Describe, Paste,
    PasteKeepBoth, KeepBoth, BatchQuery, BatchForget, PasteInteractive, QueuePage, ResolveAll, RunNext, PauseAll, ResumeAll, ClearFinished, RecycleGroup, DeleteGroup, RenameItem, RestoreItem, PurgeItem,
    Undo, Redo, HistoryQuery, HistoryPage, DropGroup };
enum JobState : uint32_t { Queued=1, Running, Paused, Conflict, Complete, Canceled, Skipped, Failed };
enum JobFlag : uint32_t { Move=1, Overwrite=2, Committed=4, StartPaused=8, Interleaved=16, DirectoryJob=32, Planning=64, NoReplace=128, ConflictHint=256, TrashJob=512, DeleteJob=1024, RenameJob=2048, RestoreJob=4096, PurgeJob=8192, UndoJob=16384, RedoJob=32768, LinkJob=65536 };
enum HistoryFlag : uint32_t { HistoryBlocked=1, HistoryBusy=2 };
enum HistoryKind : uint32_t { HistoryCopy=1, HistoryMove, HistoryRename, HistoryTrash };
constexpr unsigned HistoryRows=12;
struct HistoryRow {uint32_t kind,items,redo;char name[96];};
struct HistorySnapshot {uint32_t undoCount,redoCount,flags,offset,rows;HistoryRow entries[HistoryRows];};
struct DropGroupHeader {uint32_t effect,revision;char directory[user::MaxPath];};
struct Paths { char source[user::MaxPath],destination[user::MaxPath]; };
struct Request {uint32_t protocol,command,id,flags,shared;};
struct Status {uint32_t id,state,flags,result,owner; uint32_t reserved; uint64_t done,total;};
struct Reply {uint32_t protocol,result;Status status;};
constexpr unsigned QueueRows=12, QueueNameBytes=96;
struct QueueRow {Status status;uint64_t bytesPerSecond;uint32_t batch;char name[QueueNameBytes];};
struct QueueSnapshot {
    uint32_t tick,count,offset,rows,active,waiting,paused,conflicts,completed,incomplete,planning,firstConflict;
    uint64_t done,total,bytesPerSecond;
    QueueRow entries[QueueRows];
};
static_assert(sizeof(QueueSnapshot)<4096,"queue page fits one shared page");
static_assert(sizeof(Request)==20 && sizeof(Status)==40 && sizeof(Reply)==48 && sizeof(Paths)==3072,"file jobs wire ABI");
static_assert(sizeof(Reply)<=user::IpcPayload,"file jobs IPC size");
inline bool terminal(uint32_t state){return state>=Complete && state<=Failed;}
inline bool runnable(uint32_t state){return state==Queued || state==Running;}
inline bool valid(const Request& r){
    if(r.protocol!=Protocol)return false;
    if(r.command==Submit)return !r.id && r.shared && !(r.flags&~uint32_t(Move|Overwrite|StartPaused));
    if(r.command==List)return !r.flags && !r.shared;
    if(r.command==Describe)return r.id && !r.flags && r.shared;
    // Paste: snapshot generation in id, clipboard service PID in flags,
    // destination directory in the shared Paths record. No overwrite flag.
    if(r.command==Paste || r.command==PasteKeepBoth || r.command==PasteInteractive)return r.id && r.flags && r.flags<0x80000000u && r.shared;
    if(r.command==DropGroup)return r.id && r.id<=4096 && r.flags>=sizeof(DropGroupHeader)+r.id*4 && r.flags<=sizeof(DropGroupHeader)+1048576 && r.shared;if(r.command==RecycleGroup || r.command==DeleteGroup)return r.id && r.id<=4096 && r.flags>=r.id*4 && r.flags<=1048576 && r.shared;
    if(r.command==RenameItem || r.command==RestoreItem || r.command==PurgeItem)return !r.id && !r.flags && r.shared;
    if(r.command==QueuePage)return r.shared && r.flags>0 && r.flags<=QueueRows;
    if(r.command==HistoryPage)return r.shared && r.flags>0 && r.flags<=HistoryRows;
    if(r.command==Undo || r.command==Redo || r.command==HistoryQuery)return !r.id && !r.flags && !r.shared;
    if(r.command==ResolveAll)return r.id && !r.shared && (r.flags==Replace || r.flags==Skip || r.flags==KeepBoth);
    if(r.command==PauseAll || r.command==ResumeAll || r.command==ClearFinished)return !r.id && !r.flags && !r.shared;
    if(r.command==KeepBoth || r.command==BatchQuery || r.command==BatchForget || r.command==RunNext)return r.id && !r.flags && !r.shared;
    return r.command>=Query && r.command<=Forget && r.id && !r.flags && !r.shared;
}
}
