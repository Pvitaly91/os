#pragma once
#include "core/smp.hpp"
#include "user_frame.hpp"
namespace os::x86 {
void startSmp();
void stopSmp();
smp::Info smpInfo();
void smpCpuStats(smp::CpuStats&);
bool smpOnline(unsigned apicId);
bool smpCanSchedule();
void smpSubsystemStopping(bool stopping);
uint32_t smpCompute(uint32_t owner,smp::Compute&);
void smpAbandon(uint32_t owner);
bool smpSubmitUser(uint32_t owner,UserFrame&,uint32_t directory,unsigned fpMode,uint32_t caps);
uint32_t smpBspId();
bool smpUserDone(uint32_t owner);
bool smpCollectUser(uint32_t owner,UserFrame&,uint32_t& faultAddress,uint32_t& elapsed);
void smpQuiesce(uint32_t directory=0);
constexpr unsigned SmpTimerVector=0xf2,SmpWakeVector=0xf1,SmpSyncWakeVector=0xf3;
void smpNotifySync();
void smpSyncWake();
struct StorageWork {void (*run)(void*);void* context;void* stackTop;uint32_t domains;volatile uint32_t done;};
bool smpSubmitStorage(StorageWork&);
uint32_t smpStorageDomains();
constexpr unsigned SmpStorageWakeVector=0xf4;
void smpStorageWake();
}
