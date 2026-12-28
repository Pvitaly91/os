#ifndef OS_BLOCK_H
#define OS_BLOCK_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t Sector;
enum { BLOCK_SIZE = 512, BLOCK_SLOTS = 2 };
enum { BLOCK_OFFLINE = 1, BLOCK_READ_ONLY = 2 };

/* Functions return 0 on success, except status which returns a bit mask.
   The device and its context must outlive the binding. */
typedef struct BlockDevice {
    void *context;
    uint16_t sector_size;
    Sector sectors;
    int (*initialize)(struct BlockDevice *device);
    unsigned (*status)(void *context);
    int (*read)(void *context, Sector first, uint32_t count, uint8_t *data);
    int (*write)(void *context, Sector first, uint32_t count, const uint8_t *data);
    int (*sync)(void *context);
} BlockDevice;

int block_bind(unsigned slot, BlockDevice *device);
void block_detach(unsigned slot);

#ifdef __cplusplus
}
#endif
#endif
