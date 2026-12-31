#ifndef OS_WAL3_H
#define OS_WAL3_H
#include "storage/block.h"

/* Internal engine. Every call is under the physical-domain reservation;
   the block adapter also takes the short-lived journal resource lease. */
int wal3_open(unsigned,BlockDevice*,const uint8_t*,Sector*);
void wal3_reset(unsigned);
int wal3_enabled(unsigned);
int wal3_explicit(unsigned);
int wal3_pending(unsigned);
int wal3_flush(unsigned,BlockDevice*);
int wal3_begin(unsigned,BlockDevice*,BlockTransaction*,int implicit);
int wal3_read(unsigned,BlockDevice*,const BlockTransaction*,Sector,uint32_t,uint8_t*);
int wal3_stage(unsigned,BlockDevice*,const BlockTransaction*,Sector,uint32_t,const uint8_t*);
int wal3_reserve(unsigned,BlockDevice*,const BlockTransaction*,uint32_t,uint32_t);
int wal3_end(unsigned,BlockDevice*,const BlockTransaction*,int);
int wal3_implicit(unsigned,BlockTransaction*);
int wal3_selectable(unsigned,const BlockTransaction*);
void wal3_stats(BlockTransactionStats*);
#endif
