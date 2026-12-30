#ifndef NDS_PLATFORM_H
#define NDS_PLATFORM_H

/**
 * Interface between the game side, written against libultra, and the platform side, written
 * against libnds. It only uses standard types as both define their own.
 */

#include <stdint.h>
#include <stddef.h>

enum {
    NDS_KEY_A = 1 << 0,
    NDS_KEY_B = 1 << 1,
    NDS_KEY_SELECT = 1 << 2,
    NDS_KEY_START = 1 << 3,
    NDS_KEY_RIGHT = 1 << 4,
    NDS_KEY_LEFT = 1 << 5,
    NDS_KEY_UP = 1 << 6,
    NDS_KEY_DOWN = 1 << 7,
    NDS_KEY_R = 1 << 8,
    NDS_KEY_L = 1 << 9,
    NDS_KEY_X = 1 << 10,
    NDS_KEY_Y = 1 << 11,
};

// nds_platform.c
void nds_rom_read(uint32_t offset, void *dest, size_t size);
void nds_wait_vblank(void);
void nds_flush_range(const void *addr, size_t size);
uint32_t nds_read_keys(void);
uint32_t nds_ticks(void); // 33.5 MHz
int nds_save_read(void *dest, size_t size);
int nds_save_write(const void *src, size_t size);
int nds_enter_critical(void);
void nds_leave_critical(int state);
void nds_vram_unlock(void);
void nds_vram_lock(void);
void nds_dma_copy(const void *src, void *dest, size_t size);
void nds_start_audio(void *mixer);
void nds_audio_ready(void);
void *nds_alloc(size_t size);
void *nds_alloc_largest(size_t *size, size_t reserve);
int nds_is_dsi(void);

// Called by interrupts
void nds_vblank_game(void);
void nds_audio_update(void);

// nds_main.c
void nds_game_main(void);

// nds_renderer.c
void nds_renderer_init(void);
void nds_renderer_draw(const void *displayList);
// Results of loads that are repeated in every frame. Data are only valid if nothing has written over them.
struct NdsRepeat {
    const void *source, *dest;
    uint32_t size, sum;
};
int nds_begin_kart_load(const void *rom, void *dest, uint32_t size);
void nds_end_kart_load(const void *rom, void *dest, uint32_t size);
int nds_is_repeat(const struct NdsRepeat *r, const void *source, const void *dest, uint32_t size);
void nds_set_repeat(struct NdsRepeat *r, const void *source, const void *dest, uint32_t size);
void nds_texture_changed(const void *addr, size_t size);

// nds_audio.c
void nds_audio_init(void);
void *nds_scratch(size_t size); // only usable until the next frame is drawn

#endif // NDS_PLATFORM_H
