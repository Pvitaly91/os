#pragma once
/* Guest only. No callbacks or clock reads on the normal filesystem path. */
#ifdef OS_IDE_TRACE
#ifdef __cplusplus
extern "C" {
#endif
unsigned trace_storage_bytes(void);
void trace_storage(void* buffer);
void trace_io(const char* name, unsigned slot, unsigned result, unsigned requested, unsigned done);
void trace_command(unsigned slot, unsigned cmd, unsigned lba, unsigned count, unsigned index);
void trace_wait(const char* phase, unsigned status, unsigned error, unsigned polls, unsigned elapsed, int rc);
void trace_dump(void);
#ifdef __cplusplus
}
#endif
#else
#define trace_io(...) ((void)0)
#define trace_command(...) ((void)0)
#define trace_wait(...) ((void)0)
#define trace_dump() ((void)0)
#endif
