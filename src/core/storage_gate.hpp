#pragma once
#include <stdint.h>
namespace os::storage {
// Sole owner is the BSP scheduler. Reservations are atomic multi-domain
// transactions, not CPU spinlocks held while a task is suspended.
class Gate {
    struct Lock { unsigned owner,depth; } locks[32]{};
public:
    uint32_t owned(unsigned owner) const {
        uint32_t mask=0;for(unsigned i=0;i<32;++i)if(locks[i].depth&&locks[i].owner==owner)mask|=1u<<i;return mask;
    }
    bool busy() const {for(const auto& l:locks)if(l.depth)return true;return false;}
    unsigned owners() const {
        unsigned count=0;for(unsigned i=0;i<32;++i)if(locks[i].depth){
            bool first=true;for(unsigned j=0;j<i;++j)if(locks[j].depth&&locks[j].owner==locks[i].owner){first=false;break;}
            if(first)++count;
        }return count;
    }
    bool canNest(uint32_t mask,unsigned owner)const {const auto held=owned(owner);return !held||!(mask&~held);}
    bool available(uint32_t mask,unsigned owner)const{
        if(!mask||!canNest(mask,owner))return false;
        for(unsigned i=0;i<32;++i)if((mask&(1u<<i))&&locks[i].depth&&locks[i].owner!=owner)return false;
        return true;
    }
    bool acquire(uint32_t mask,unsigned owner){
        if(!available(mask,owner))return false;
        for(unsigned i=0;i<32;++i)if(mask&(1u<<i)){locks[i].owner=owner;++locks[i].depth;}
        return true;
    }
    bool release(uint32_t mask,unsigned owner){
        if(!mask||(mask&~owned(owner)))return false;
        for(unsigned i=0;i<32;++i)if(mask&(1u<<i)){if(!--locks[i].depth)locks[i].owner=0;}
        return true;
    }
};
}

