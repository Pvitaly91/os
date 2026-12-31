#include "storage/metadata_lock.h"
#include <atomic>
#include <mutex>
#include <thread>
#include <cstdio>

namespace {
std::mutex table;
uint32_t enter(){table.lock();return 0;}
void leave(uint32_t){table.unlock();}
}
int main(){
    metadata_lock_init(enter,leave);
    MetadataLease fat{},bitmap{},directory{},reader{},other{},combined{},invalid{};
    if(metadata_lock_try(0,0,META_FAT,&fat)!=1||
       metadata_lock_try(0,0,META_BITMAP,&bitmap)!=1||
       metadata_lock_try(0,META_DIRECTORY,0,&directory)!=1||
       metadata_lock_try(0,META_DIRECTORY,0,&reader)!=1||
       metadata_lock_try(1,0,META_ALL,&other)!=1)return 1;
    // No partial reservation: a disjoint INFO resource remains available.
    if(metadata_lock_try(0,0,META_FAT|META_INFO,&combined)!=0||
       combined.held||metadata_lock_try(0,0,META_INFO,&combined)!=1)return 2;
    if(metadata_lock_release(&combined)||metadata_lock_try(0,0,META_DIRECTORY,&combined)!=0||
       metadata_lock_try(0,META_FAT,0,&combined)!=0)return 3;
    MetadataLease copy=directory;
    if(metadata_lock_release(&copy)!=-1||
       metadata_lock_try(0,META_FAT,META_FAT,&invalid)!=-1||
       metadata_lock_release(&invalid)!=-1)return 4;
    if(metadata_lock_release(&reader)||metadata_lock_release(&directory)||
       metadata_lock_release(&bitmap)||metadata_lock_release(&fat)||metadata_lock_release(&other))return 5;
    // Real host threads contend for the same class and proceed on a
    // disjoint class; no scheduler or device operation in the lock guard.
    std::atomic<bool> held{false},finished{false},good{true};
    std::thread a([&]{
        MetadataLease l{};
        if(metadata_lock_try(3,0,META_FAT,&l)!=1)good=false;
        held=true;while(!finished.load())std::this_thread::yield();
        if(metadata_lock_release(&l))good=false;
    });
    std::thread b([&]{
        while(!held.load())std::this_thread::yield();
        MetadataLease l{},conflict{};
        if(metadata_lock_try(3,0,META_DIRECTORY,&l)!=1||
           metadata_lock_try(3,META_FAT,0,&conflict)!=0)good=false;
        if(metadata_lock_release(&l))good=false;
        finished=true;
    });
    a.join();b.join();if(!good)return 6;
    std::atomic<unsigned> writers{0},readers{0},acquired{0};
    auto stress=[&](bool write){
        for(unsigned i=0;i<4000;++i){
            MetadataLease l{};
            while(metadata_lock_try(2,write?0:META_FAT,write?META_FAT:0,&l)==0)std::this_thread::yield();
            if(!l.held){good=false;return;}
            if(write){if(writers.fetch_add(1)||readers.load())good=false;}
            else{++readers;if(writers.load())good=false;}
            if(write)--writers;else --readers;
            ++acquired;if(metadata_lock_release(&l)){good=false;return;}
        }
    };
    std::thread r1(stress,false),r2(stress,false),w1(stress,true),w2(stress,true);
    r1.join();r2.join();w1.join();w2.join();
    MetadataLockStats s{};metadata_lock_stats(&s);
    if(!good||acquired!=16000||s.active||s.invalid!=3||s.peak<5||s.conflicts<4)return 7;
    std::printf("PASS metadata locks: 16000 threaded leases, peak=%u conflicts=%u active=%u\n",s.peak,s.conflicts,s.active);
}
