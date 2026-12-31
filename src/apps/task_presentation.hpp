#pragma once
#include "apps/desktop.hpp"
#include <string.h>
#include "apps/task_monitor.hpp"
#include "apps/settings_units.hpp"
#ifdef OS_USER_DOCUMENT
#include "apps/user_api.hpp"
#endif
namespace os::app {
inline module::Id processPresentation(const TaskInfo& t,char (&name)[112]){
    char fallback[13];module::diskFilename(t.program,fallback);memcpy(name,fallback,strlen(fallback)+1);
#ifdef OS_USER_DOCUMENT
    if(t.program==module::Id::External){
        user::ApplicationMetadataResult m{};const user::TaskMetadataRequest r{t.id,user::address(&m)};
        if(user::invoke(user::Call::TaskMetadata,user::address(&r))==user::Ok){
            memcpy(name,m.name,sizeof name);
            return module::presentedIcon(t.program,m.art);
        }
    }
#endif
    return t.program;
}
inline const char* stateName(TaskState s) {
    switch (s) {
    case TaskState::Ready: return "Ready";
    case TaskState::Running: return "Running";
    case TaskState::WaitingChild: return "Waiting child";
    case TaskState::WaitingInput: return "Waiting input";
    case TaskState::Exited: return "Exited";
    case TaskState::Sleeping: return "Sleeping";
    case TaskState::WaitingIpc: return "Waiting IPC";
    case TaskState::WaitingSync: return "Waiting Sync";
    case TaskState::WaitingApp: return "Waiting App";
    case TaskState::WaitingWindow: return "Waiting Window";
    case TaskState::WaitingPanel: return "Waiting Panel";
    case TaskState::WaitingDisplay: return "Waiting Display";
    case TaskState::WaitingWm: return "Waiting WM";
    case TaskState::WaitingStorage: return "Waiting FS";
    case TaskState::WaitingDisk: return "Waiting Disk";
    case TaskState::WaitingFiles: return "Waiting changes";
    case TaskState::RunningRemote: return "Running (AP)";
    }
    return "Unknown";
}
inline const char* compactState(TaskState s) {
    if(s==TaskState::Running)return "Running";
    if(s==TaskState::RunningRemote)return "Running AP";
    if(s==TaskState::Ready)return "Ready";
    if(s==TaskState::Sleeping)return "Sleep";
    if(s==TaskState::Exited)return "Exited";
    return "Waiting";
}
inline void percentText(char* out,unsigned value) {char* p=desktop::number(out,value);*p++='%';*p=0;}
inline void cpuText(const settings::TaskMonitor& m,char (&out)[96]){
    char* p=out;
    for(unsigned i=m.cpuPage;i<m.cpuCount&&i<m.cpuPage+3;++i){
        if(i!=m.cpuPage){*p++=' ';*p++=' ';}
        *p++='C';*p++='P';*p++='U';p=desktop::number(p,m.cpuId[i]);*p++=':';
        if(m.cpuValid){p=desktop::number(p,m.cpuLoad[i]);*p++='%';}else{*p++='-';*p++='-';}
    }
    if(m.cpuCount>3){const char* hint="  F6 More";while(*hint)*p++=*hint++;}
    *p=0;
}
inline void totalsText(const settings::TaskMonitor& m,char* cpu,char* ram) {
    char* p=desktop::number(cpu,m.overallCpu);*p++='%';*p=0;
    p=desktop::number(ram,m.ramPercent());*p++='%';*p++=' ';*p++='(';
    p=settings::mib(p,m.totals.totalKiB-m.totals.freeKiB);*p++='/';
    p=settings::mib(p,m.totals.totalKiB);const char* unit=" MiB)";while((*p++=*unit++)){}
}
}
