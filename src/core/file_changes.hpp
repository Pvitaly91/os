#pragma once
#include <stdint.h>

namespace os {
// One coalescing generation per mounted drive. Subscribers keep their own
// cursor; no bounded per-process queue or allocation can lose a notification.
struct FileChanges {
    uint32_t revision=0,drive[26]{};
    void publish(char letter){
        if(letter<'A' || letter>'Z')return;
        if(!++revision)++revision;
        drive[letter-'A']=revision;
    }
    uint32_t changed(uint32_t since,uint32_t mask)const{
        uint32_t result=0;
        for(unsigned i=0;i<26;++i)if((mask&(1u<<i)) && drive[i] &&
            (!since || int32_t(drive[i]-since)>0))result|=1u<<i;
        return result;
    }
};
}
