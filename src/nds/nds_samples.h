#ifndef NDS_SAMPLES_H
#define NDS_SAMPLES_H

#include <ultra64.h>

void nds_samples_init(void* cache, size_t size);
void nds_samples_tick(void);
void nds_request_sample(u32 rom, u32 size);
void* nds_find_sample(u32 rom, u32 size, u8* hint);
void nds_load_samples(u32 limit);

#endif // NDS_SAMPLES_H
