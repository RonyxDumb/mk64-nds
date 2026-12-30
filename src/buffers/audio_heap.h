#ifndef AUDIO_HEAP_H
#define AUDIO_HEAP_H

#include <PR/ultratypes.h>
#include <mk64.h>

#ifdef TARGET_NDS
#define AUDIO_HEAP_SIZE 0x18000 // without the buffers of the audio microcode
#else
#define AUDIO_HEAP_SIZE 0x48C00
#endif
#define AUDIO_HEAP_INIT_SIZE 0x2600

#endif // AUDIO_HEAP_H
