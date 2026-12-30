/**
 * Starts the game on the DS. The N64 game uses a thread for each of video, game logic and audio.
 * Here, the game loop is all that runs on the main thread and everything else is an interrupt.
 */
#include <ultra64.h>
#include <macros.h>
#include <defines.h>
#include <string.h>

#include "main.h"
#include "buffers.h"
#include "racing/memory.h"

#include "nds_main.h"
#include "nds_platform.h"

#define ROM_SYMBOL(name) extern u8 name[]

ROM_SYMBOL(_kart_texturesSegmentRomStart);
ROM_SYMBOL(_kart_texturesSegmentRomEnd);
ROM_SYMBOL(_audio_banksSegmentRomStart);
ROM_SYMBOL(_instrument_setsSegmentRomEnd);

extern void audio_init(void);
extern OSMesg gDmaMesgBuf[1];

/*
 * ROM access
 */

// These are read all the time during a race, and also from interrupts in case of audio
static struct {
    const u8 *start, *end;
    u8* data;
} sLoadedRom[2] = {
    { _audio_banksSegmentRomStart, _instrument_setsSegmentRomEnd },
    { _kart_texturesSegmentRomStart, _kart_texturesSegmentRomEnd },
};

static void load_rom(void) {
    int i;
    for (i = 0; i < 2; i++) {
        u32 size = ALIGN16(sLoadedRom[i].end - sLoadedRom[i].start);
        u8* data = nds_alloc(size);
        nds_rom_read((u32) sLoadedRom[i].start, data, size);
        nds_flush_range(data, size);
        sLoadedRom[i].data = data;
    }
}

void* nds_rom_to_ram(const void* romAddr) {
    const u8* addr = romAddr;
    int i;
    for (i = 0; i < 2; i++) {
        if (addr >= sLoadedRom[i].start && addr < sLoadedRom[i].end && sLoadedRom[i].data != NULL) {
            return sLoadedRom[i].data + (addr - sLoadedRom[i].start);
        }
    }
    return NULL;
}

s32 osPiStartDma(OSIoMesg* mb, s32 priority, s32 direction, uintptr_t devAddr, void* vAddr, size_t nbytes,
                 OSMesgQueue* mq) {
    const void* loaded = nds_rom_to_ram((const void*) devAddr);

    if (loaded != NULL) {
        memcpy(vAddr, loaded, nbytes);
    } else if (devAddr >= 0x01000000) { // a pointer to a sample or bank in RAM
        memcpy(vAddr, (const void*) devAddr, nbytes);
    } else {
        nds_rom_read(devAddr, vAddr, nbytes);
    }
    if (loaded == NULL || devAddr >= (uintptr_t) _kart_texturesSegmentRomStart) {
        nds_texture_changed(vAddr, nbytes);
    }
    osSendMesg(mq, (OSMesg) mb, OS_MESG_NOBLOCK);
    return 0;
}

/*
 * Code segments
 */

#define SEGMENT_SECTIONS(name)                                          \
    extern u8 __start_##name##_data[], __stop_##name##_data[];          \
    extern u8 __start_##name##_bss[], __stop_##name##_bss[];            \
    static u8* s_##name##_copy;                                         \
    void nds_reset_##name##_segment(void) {                             \
        size_t size = __stop_##name##_data - __start_##name##_data;     \
        if (s_##name##_copy == NULL) {                                  \
            s_##name##_copy = nds_alloc(size);                          \
            memcpy(s_##name##_copy, __start_##name##_data, size);       \
        }                                                               \
        memcpy(__start_##name##_data, s_##name##_copy, size);           \
        bzero(__start_##name##_bss, __stop_##name##_bss - __start_##name##_bss); \
    }

SEGMENT_SECTIONS(racing)
SEGMENT_SECTIONS(ending)

/*
 * Video
 */

extern s16 sNumVBlanks;
static volatile u32 sVBlankCount;
static u32 sLastFrame;

void nds_vblank_game(void) {
    sNumVBlanks++;
    gVBlankTimer += V_BlANK_TIMER_ITER;
    sVBlankCount++;
}

/**
 * Draw a frame, and wait so that the game runs at 30 FPS at most.
 */
int nds_elapsed_ticks(void) {
    static u32 sLastTick;
    u32 now = sVBlankCount;
    u32 ticks = now - sLastTick;

    sLastTick = now;
    return (ticks < 2) ? 2 : (ticks > 5) ? 5 : ticks;
}

void exec_display_list(struct SPTask* spTask) {
    nds_renderer_draw(spTask->task.t.data_ptr);
    while (sVBlankCount - sLastFrame < 2) {
        nds_wait_vblank();
    }
    sLastFrame = sVBlankCount;
}

void set_vblank_handler(s32 index, struct VblankHandler* handler, OSMesgQueue* queue, OSMesg* msg) {
}

void nds_game_main(void) {
    osTvType = TV_TYPE_NTSC;
    osMemSize = 0x400000;
    wasSoftReset = 0;

    load_rom();
    nds_renderer_init();

    gPhysicalFramebuffers[0] = (u16*) &gFramebuffer0;
    gPhysicalFramebuffers[1] = (u16*) &gFramebuffer1;
    gPhysicalFramebuffers[2] = (u16*) &gFramebuffer2;
    osCreateMesgQueue(&gDmaMesgQueue, gDmaMesgBuf, 1);

    setup_game_memory();
    audio_init();
    nds_audio_init();
    thread5_game_loop(NULL);
}
