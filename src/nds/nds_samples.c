/**
 * A cache for instrument samples. The sound hardware plays them from RAM, but all of them together
 * need 2 MB. Samples are requested by the audio interrupt, and loaded by the main thread.
 */
#include <ultra64.h>
#include <string.h>

#include "nds_platform.h"
#include "nds_samples.h"

#define MAX_SAMPLES 256
#define MAX_REQUESTS 64
#define NO_REPLACE_TIME 2 // updates for which the ARM7 may still use the old channel state

struct Sample {
    u32 rom; // position in the ROM data
    u32 start, size; // in the cache
    u32 lastUse;
    int ready;
};

static u8* sCache;
static u32 sCacheSize;
static struct Sample sSamples[MAX_SAMPLES]; // sorted by position in the cache
static int sNumSamples;
static struct {
    u32 rom, size;
} sRequests[MAX_REQUESTS];
static volatile int sNumRequests;
static u32 sTime;

void nds_samples_init(void* cache, size_t size) {
    sCache = cache;
    sCacheSize = size;
}

void nds_samples_tick(void) {
    sTime++;
}

/**
 * Load a sample later on. May be used from interrupts.
 */
void nds_request_sample(u32 rom, u32 size) {
    int state = nds_enter_critical(), i;

    for (i = 0; i < sNumSamples && sSamples[i].rom != rom; i++) {}
    if (i == sNumSamples) {
        for (i = 0; i < sNumRequests && sRequests[i].rom != rom; i++) {}
        if (i == sNumRequests && i < MAX_REQUESTS) {
            sRequests[i].rom = rom;
            sRequests[i].size = size;
            sNumRequests++;
        }
    }
    nds_leave_critical(state);
}

/**
 * Get the address of a sample that is about to be played, or NULL if it has to be loaded first.
 * Only used by the audio interrupt. The hint is where the sample was the last time.
 */
void* nds_find_sample(u32 rom, u32 size, u8* hint) {
    int i = *hint;

    if (i < sNumSamples && sSamples[i].rom == rom && sSamples[i].ready) {
        sSamples[i].lastUse = sTime;
        return sCache + sSamples[i].start;
    }
    for (i = 0; i < sNumSamples; i++) {
        if (sSamples[i].rom == rom) {
            sSamples[i].lastUse = sTime;
            *hint = i;
            return sSamples[i].ready ? sCache + sSamples[i].start : NULL;
        }
    }
    nds_request_sample(rom, size);
    return NULL;
}

static void remove_sample(int index) {
    sNumSamples--;
    memmove(&sSamples[index], &sSamples[index + 1], (sNumSamples - index) * sizeof(sSamples[0]));
}

/**
 * Find space for a sample and remove the least recently used ones to get it.
 * Returns its index, or -1 if there is no space as too much is being played.
 */
static int allocate(u32 size) {
    while (1) {
        u32 position = 0, oldestAge = 0;
        int oldest = -1, i;

        for (i = 0; i <= sNumSamples; i++) {
            u32 end = (i < sNumSamples) ? sSamples[i].start : sCacheSize;

            if (end - position >= size && sNumSamples < MAX_SAMPLES) {
                memmove(&sSamples[i + 1], &sSamples[i], (sNumSamples - i) * sizeof(sSamples[0]));
                sNumSamples++;
                sSamples[i].start = position;
                sSamples[i].size = size;
                return i;
            }
            if (i < sNumSamples) {
                u32 age = sTime - sSamples[i].lastUse;
                position = end + sSamples[i].size;
                if (age > NO_REPLACE_TIME && age > oldestAge) {
                    oldest = i;
                    oldestAge = age;
                }
            }
        }
        if (oldest < 0) {
            return -1;
        }
        remove_sample(oldest);
    }
}

/**
 * Load samples until an amount of data was read. Must not be used from interrupts.
 */
void nds_load_samples(u32 limit) {
    u32 total = 0;

    while (sNumRequests > 0 && total < limit) {
        int state = nds_enter_critical(), index, i;
        u32 rom = sRequests[0].rom, size = sRequests[0].size;

        sNumRequests--;
        memmove(&sRequests[0], &sRequests[1], sNumRequests * sizeof(sRequests[0]));
        index = allocate((size + 31) & ~31);
        if (index >= 0) {
            sSamples[index].rom = rom;
            sSamples[index].lastUse = sTime;
            sSamples[index].ready = 0;
        }
        nds_leave_critical(state);

        if (index >= 0) {
            // Only this function moves samples, so the index stays valid
            u8* data = sCache + sSamples[index].start;
            nds_rom_read(rom, data, size);
            nds_flush_range(data, size);
            state = nds_enter_critical();
            for (i = 0; i < sNumSamples; i++) {
                if (sSamples[i].rom == rom) {
                    sSamples[i].ready = 1;
                }
            }
            nds_leave_critical(state);
        }
        total += size;
    }
}
