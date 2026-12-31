#include "core/acpi.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace os;
static uint8_t mem[0x100000];
static const uint8_t* read(uint32_t a,uint32_t n){return a<sizeof mem&&n<=sizeof mem-a?mem+a:nullptr;}
static void put(unsigned a,uint32_t v,unsigned n=4){for(unsigned i=0;i<n;++i)mem[a+i]=uint8_t(v>>(8*i));}
static void fix(unsigned a,unsigned n,unsigned k){mem[a+k]=0;uint8_t sum=0;for(unsigned i=0;i<n;++i)sum+=mem[a+i];mem[a+k]=uint8_t(-sum);}
static void table(unsigned a,const char* s,unsigned n){memcpy(mem+a,s,4);put(a+4,n);mem[a+8]=3;fix(a,n,9);}
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(){
    constexpr unsigned r=0xe0000,root=0xe1000,f=0xe2000,d=0xe3000,h=0xe4000,m=0xe5000;
    auto c=acpi::discover({read},0);CHECK(!c.status.flags);
    memcpy(mem+r,"RSD PTR ",8);mem[r+15]=2;put(r+16,root);put(r+20,36);fix(r,20,8);fix(r,36,32);
    table(root,"RSDT",48);put(root+36,f);put(root+40,h);put(root+44,m);fix(root,48,9);
    table(m,"APIC",64);put(m+36,0xfee00000);put(m+40,1);mem[m+44]=0;mem[m+45]=8;put(m+48,1);mem[m+52]=1;mem[m+53]=12;mem[m+54]=2;put(m+56,0xfec00000);fix(m,64,9);
    table(h,"HPET",56);mem[h+41]=64;put(h+44,0xfed00000u);fix(h,56,9);
    table(f,"FACP",196);put(f+40,d);put(f+48,0xb2);mem[f+52]=0xf1;put(f+64,0x604);mem[f+89]=2;put(f+109,2,2);put(f+112,1u<<10);
    mem[f+116]=1;mem[f+117]=8;mem[f+119]=1;put(f+120,0xcf9);mem[f+128]=6;fix(f,196,9);
    const uint8_t aml[]={0x08,'_','S','5','_',0x12,0x06,2,0x0a,5,0x0a,5,
        0x5b,0x82,0x25,'B','A','T','0',0x08,'_','H','I','D',0x0d,'P','N','P','0','C','0','A',0,
        0x08,'_','B','S','T',0x12,0x0d,4,0x0a,1,0x0a,2,0x0b,0xe8,3,0x0b,0x98,0x3a};
    table(d,"DSDT",36+sizeof aml);memcpy(mem+d+36,aml,sizeof aml);
    // Device/package lengths include the PkgLength encoding, not the opcode.
    mem[d+36+14]=uint8_t(sizeof aml-14);
    // Set the correct BST length (1 length byte + 1 count + 10 integer bytes).
    for(unsigned i=36;i<36+sizeof aml-1;++i)if(mem[d+i]==0x12&&mem[d+i+1]==0x0d)mem[d+i+1]=12;
    fix(d,36+sizeof aml,9);
    c=acpi::discover({read},0);
    CHECK(c.status.flags&power::Shutdown);CHECK(c.status.flags&power::Reset);CHECK(c.pm1a.address==0x604&&c.s5a==5&&c.s5b==5);CHECK(c.reset.address==0xcf9);
    CHECK(acpi::sleepValue(0xffffffffu,5,false)==0xffffd7ffu);CHECK(acpi::sleepValue(1,5,true)==0x3401u);
    CHECK(c.hpetAddress==0xfed00000u);
    CHECK(c.interrupts.valid&&c.interrupts.cpuCount==1&&c.interrupts.ioCount==1);
    mem[m+9]++;CHECK(!acpi::discover({read},0).interrupts.valid);mem[m+9]--;
    mem[h+9]++;CHECK(!acpi::discover({read},0).hpetAddress);mem[h+9]--;
    CHECK(c.status.batteries==1);
    CHECK(c.status.batteryState==1&&c.status.remaining==1000&&c.status.voltage==15000&&c.status.rate==2);
    const uint8_t fake[]={0x11,0x0f,0x0a,12,0x08,'_','S','5','_',0x12,0x06,2,0x0a,5,0x0a,5};
    acpi::Config blocked;acpi::aml(blocked,fake,fake+sizeof fake);CHECK(!blocked.hasS5);
    CHECK(c.status.acOnline==power::Unknown);
    mem[d+9]++;c=acpi::discover({read},0);CHECK(!(c.status.flags&power::Shutdown)&&c.status.flags&power::Reset);
    mem[root+9]++;c=acpi::discover({read},0);CHECK(c.status.flags==power::Firmware);
    mem[r+32]++;c=acpi::discover({read},0);CHECK(!c.status.flags);
    std::puts("ACPI table validation, S5, reset, battery namespace and malformed checks PASS");
}
