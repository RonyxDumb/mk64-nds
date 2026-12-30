#ifndef NDS_CHANNELS_H
#define NDS_CHANNELS_H

#include <stdint.h>

// Once per frame. See also NDS_SEQUENCE_STEPS
#define AUDIO_UPDATE_RATE 60

/**
 * State of the sound channels, written by the ARM9 and played by the ARM7.
 */
struct NdsChannel {
    uint32_t source;  // address in main memory
    uint32_t control; // value for SOUNDxCNT, or 0 to stop the channel
    uint16_t timer;
    uint16_t loopStart; // in words
    uint32_t length;    // in words
    uint32_t restart;   // the sample starts over when this changes
};

struct NdsMixer {
    struct NdsChannel channels[16];
};

#endif // NDS_CHANNELS_H
