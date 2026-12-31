#pragma once
#include "core/program.hpp"
#include "core/smp.hpp"
#ifdef OS_USER_DOCUMENT
#include "apps/user_api.hpp"
#endif

namespace os::app::settings {
inline unsigned percent(uint32_t delta,uint32_t elapsed) {
    return !elapsed?0:delta>=elapsed?100:unsigned(uint64_t(delta)*100/elapsed);
}
enum Filter : unsigned { TaskApplications, TaskSystemFilter, TaskAll };
struct ProcessRow {TaskInfo info;unsigned cpu;};
class TaskMonitor {
    struct Sample {uint32_t id,ticks;unsigned cpu;};
    Sample previous[MaxTasks]{};
    unsigned samples=0;
    TaskTotals baseline{};
    bool sampled=false;
#ifdef OS_USER_DOCUMENT
    smp::CpuStats previousCpu{};
#endif
public:
    ProcessRow rows[MaxTasks]{};
    TaskTotals totals{};
    unsigned count=0,overallCpu=0,top=0,filter=TaskApplications;
    uint32_t selected=0,confirm=0;
    bool valid=false;
    unsigned cpuCount=0,cpuPage=0;
    unsigned cpuId[256]{},cpuLoad[256]{};
    bool cpuValid=false;
    const char* notice=nullptr;
    void refresh(const TaskApi& api) {
        TaskInfo data[MaxTasks]{};
        TaskTotals now{};
        unsigned n=api.snapshot?api.snapshot(data,MaxTasks,now):api.list?api.list(data,MaxTasks):0;
        if(n>MaxTasks)n=MaxTasks;
        const uint32_t dt=now.ticks-baseline.ticks;
        const bool advance=!sampled || dt>=50;
        if(sampled && advance){overallCpu=percent(now.busyTicks-baseline.busyTicks,dt);valid=true;}
        Sample next[MaxTasks]{};
        count=0;totals=now;
        for(unsigned i=0;i<n;++i) {
            const auto& t=data[i];
            const bool system=(t.flags&TaskSystem)!=0 || module::location(t.program)==module::Folder::SYSTEM;
            unsigned cpu=0;
            for(unsigned j=0;j<samples;++j)if(previous[j].id==t.id) {
                cpu=advance && sampled?percent(t.cpuTicks-previous[j].ticks,dt):previous[j].cpu;break;
            }
            next[i]={t.id,t.cpuTicks,cpu};
            if(filter==TaskAll || (filter==TaskSystemFilter)==system)rows[count++]={t,cpu};
        }
        // Present stable, ascending PIDs even when the scheduler reuses slots.
        for(unsigned i=1;i<count;++i) {
            const auto row=rows[i];unsigned j=i;
            while(j && rows[j-1].info.id>row.info.id){rows[j]=rows[j-1];--j;}
            rows[j]=row;
        }
        if(advance){for(unsigned i=0;i<n;++i)previous[i]=next[i];samples=n;baseline=now;sampled=true;}
#ifdef OS_USER_DOCUMENT
        smp::CpuStats current{};
        if(user::invoke(user::Call::SmpCpuStats,user::address(&current))==user::Ok&&current.count&&current.count<=256){
            const auto span=current.wallTicks-previousCpu.wallTicks;
            cpuCount=current.count;
            if(!previousCpu.count||span>=50){
                unsigned sum=0;
                for(unsigned i=0;i<cpuCount;++i){
                    cpuId[i]=current.rows[i].id;cpuLoad[i]=0;
                    if(span)for(unsigned j=0;j<previousCpu.count;++j)if(previousCpu.rows[j].id==cpuId[i]){
                        cpuLoad[i]=percent(current.rows[i].busyTicks-previousCpu.rows[j].busyTicks,span);break;
                    }
                    sum+=cpuLoad[i];
                }
                cpuValid=previousCpu.count!=0;
                if(cpuValid)overallCpu=sum/cpuCount;
                previousCpu=current;
            }else if(cpuValid){unsigned sum=0;for(unsigned i=0;i<cpuCount;++i)sum+=cpuLoad[i];overallCpu=sum/cpuCount;}
        }
#endif
        if(!find(selected)){selected=count?rows[0].info.id:0;confirm=0;}
        if(confirm && !find(confirm))confirm=0;
    }
    void nextCpuPage(){if(cpuCount)cpuPage=(cpuPage+3<cpuCount)?cpuPage+3:0;}
    ProcessRow* find(uint32_t pid) {
        for(unsigned i=0;i<count;++i)if(rows[i].info.id==pid)return &rows[i];
        return nullptr;
    }
    void keepVisible(unsigned per) {
        if(!count){top=0;return;}
        if(top>=count)top=count-1;
        for(unsigned i=0;i<count;++i)if(rows[i].info.id==selected) {
            if(i<top)top=i;else if(i>=top+per)top=i-per+1;break;
        }
    }
    void select(unsigned index) {
        if(index<count){selected=rows[index].info.id;confirm=0;notice=nullptr;}
    }
    void changeFilter(unsigned value){filter=value;selected=confirm=0;top=0;notice=nullptr;}
    void move(int key,unsigned per) {
        unsigned i=0;while(i<count && rows[i].info.id!=selected)++i;
        if(i>=count)return;
        if(key==K_UP && i)--i;
        else if(key==K_DOWN && i+1<count)++i;
        else if(key==K_HOME)i=0;
        else if(key==K_END)i=count-1;
        else if(key==K_PAGEUP)i=i>=per?i-per:0;
        else if(key==K_PAGEDOWN)i=i+per<count?i+per:count-1;
        select(i);keepVisible(per);
    }
    bool canEnd(){const auto* r=find(selected);return r && (r->info.flags&TaskEndable) && !(r->info.flags&TaskEnding);}
    void end(const TaskApi& api) {
        if(!canEnd() || !api.terminate){notice="Process is protected.";confirm=0;return;}
        if(confirm!=selected){confirm=selected;notice="End process? Unsaved data may be lost.";return;}
        const auto result=api.terminate(confirm);confirm=0;
        notice=result==user::Ok?"Termination requested.":result==user::NoPeer?"Process already exited.":"Cannot end this process.";
    }
    unsigned ramPercent() const {return percent(totals.totalKiB-totals.freeKiB,totals.totalKiB);}
};
}
