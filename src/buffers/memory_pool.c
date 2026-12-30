#include <ultra64.h>
#include <macros.h>
#include <segments.h>

#ifndef MEMORY_POOL_SIZE
#define MEMORY_POOL_SIZE 0xAB630
#endif

/**
 * Memory pool variable prevents code segments flowing into the memory pool
 * for easier portability.
 * @warning should not really be used.
 */
#ifdef TARGET_NDS
ALIGNED16
#endif
u8 sMemoryPool[MEMORY_POOL_SIZE];
