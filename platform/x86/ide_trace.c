#include "machine.h"
#include "storage/trace.h"

/* Single CPU, no ATA work in IRQ handlers. Keep the lead-up to the first ATA failure
   intact while the upper layers close files and try to remove partials. */
typedef struct {
    const char *name;
    unsigned id, slot, a, b, c, d, e;
} Event;
enum { N=128 };
static Event *ring,*recovery;
unsigned trace_storage_bytes(void) { return 2*N*sizeof(Event); }
void trace_storage(void* buffer) {
    ring=buffer;
    recovery=ring ? ring+N : 0;
}
static unsigned head, tail, id, unit;
static int failed, dirty;

static void push(const char *name, unsigned slot, unsigned a, unsigned b,
                 unsigned c, unsigned d, unsigned e) {
    Event v={name,id,slot,a,b,c,d,e};
    if (!failed) ring[head++ % N]=v;
    else if (tail<N) recovery[tail++]=v;
}
void trace_command(unsigned slot, unsigned cmd, unsigned lba, unsigned count, unsigned index) {
    ++id;
    unit=slot;
    push("cmd",slot,cmd,lba,count,index,0);
    if (cmd==0x30 || cmd==0xe7) dirty=1;
}
void trace_wait(const char* phase, unsigned status, unsigned error, unsigned polls,
                unsigned elapsed, int rc) {
    push(phase,unit,status,error,polls,elapsed,(unsigned)rc);
    if (rc && dirty) failed=1;
}
void trace_io(const char* name, unsigned slot, unsigned result, unsigned requested, unsigned done) {
    push(name,slot,result,requested,done,0,0);
}
static void number(unsigned x) {
    char s[12];
    unsigned i=11;
    s[i]=0;
    do { s[--i]=(char)('0'+x%10); x/=10; } while(x);
    serial(" "); serial(s+i);
}
static void emit(const Event *v) {
    serial(v->slot?"D ":"C "); serial(v->name);
    number(v->id); number(v->a); number(v->b); number(v->c);
    number(v->d); number(v->e); serial("\r\n");
}
void trace_dump(void) {
    if (dirty || failed) {
        serial("IDE primary: C=master D=slave; id cmd/lba/count/index or status/error/polls/10ns/rc or result/request/done\r\n");
        for (unsigned i=head>N?head-N:0; i<head; ++i) emit(&ring[i%N]);
        if (failed) serial("IDE after first failure\r\n");
        for (unsigned i=0;i<tail;++i) emit(&recovery[i]);
    }
    dirty=failed=0;
    head=tail=0;
}
