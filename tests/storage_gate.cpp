#include "core/storage_gate.hpp"
int main(){
    os::storage::Gate g;
    if(g.busy() || g.owners() || !g.acquire(1,1) || !g.acquire(2,2))return 1;
    if(g.owners()!=2 || g.acquire(1,2) || g.acquire(3,3) || g.owned(3))return 2;
    if(!g.acquire(1,1) || g.acquire(3,1) || g.release(2,1))return 3;
    if(!g.release(1,1) || g.available(1,3) || !g.release(1,1))return 4;
    if(g.acquire(3,3) || g.owned(3) || !g.release(2,2))return 5;
    if(!g.acquire(3,3) || !g.acquire(2,3) || !g.release(2,3) || !g.release(3,3) || g.busy())return 6;
    if(!g.acquire(0xffffffffu,0) || g.acquire(4,1) || !g.acquire(4,0) || !g.release(4,0) || !g.release(0xffffffffu,0))return 7;
    if(g.busy() || g.owners() || g.acquire(0,1) || g.release(1,1))return 8;
    return 0;
}
