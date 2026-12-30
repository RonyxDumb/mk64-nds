/**
 * The part of the port that uses libnds: video setup, files, input, saves and interrupts.
 */
#include <nds.h>
#include <fat.h>
#include <filesystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nds_platform.h"

#define SAVE_PATH "/data/mk64-nds"
#define SAVE_FILE "mk64.sav"

static FILE *sRomFile;
static char sSaveFile[256];
static volatile uint32_t sVBlanks;

__attribute__((noreturn)) static void fail(const char *message) {
    consoleDemoInit();
    printf("\n %s\n", message);
    while (1) {
        swiWaitForVBlank();
    }
}

static void vblank_handler(void) {
    sVBlanks++;
    nds_vblank_game();
}

/**
 * The bottom screen isn't used. It has to be on without any layers to be black, as a screen that is
 * off is white.
 */
static void init_bottom_screen(void) {
    powerOn(POWER_ALL);
    lcdMainOnTop();
    BG_PALETTE_SUB[0] = RGB15(0, 0, 0);
    videoSetModeSub(MODE_0_2D);
    setBrightness(2, 0);
}

static void init_video(void) {
    videoSetMode(MODE_0_3D);
    REG_BG0CNT = BG_PRIORITY(0);

    glInit();
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankB(VRAM_B_TEXTURE_SLOT1);
    vramSetBankC(VRAM_C_TEXTURE_SLOT2);
    vramSetBankD(VRAM_D_TEXTURE_SLOT3);
    vramSetBankE(VRAM_E_TEX_PALETTE);
    vramSetBankF(VRAM_F_TEX_PALETTE_SLOT4);
    vramSetBankG(VRAM_G_TEX_PALETTE_SLOT5);
}

static void nds_platform_init(void) {
    defaultExceptionHandler();
    init_bottom_screen();
    if (isDSiMode()) {
        setCpuClock(true);
    }

    fatInitDefault(); // for saves. This may fail, as emulators can run without an SD card
    if (!nitroFSInit(NULL)) {
        fail("The files in the ROM can't be\n read. Is it started with the\n right loader?");
    }
    sRomFile = fopen("nitro:/romdata.bin", "rb");
    if (sRomFile == NULL) {
        fail("romdata.bin is missing.");
    }

    if (access("sd:/", F_OK) == 0) {
        strcpy(sSaveFile, "sd:");
    } else if (access("fat:/", F_OK) == 0) {
        strcpy(sSaveFile, "fat:");
    }
    if (sSaveFile[0] != '\0') {
        char *end = sSaveFile + strlen(sSaveFile);
        strcpy(end, "/data");
        mkdir(sSaveFile, 0777);
        strcpy(end, SAVE_PATH);
        mkdir(sSaveFile, 0777);
        strcpy(end, SAVE_PATH "/" SAVE_FILE);
    }

    init_video();
    cpuStartTiming(0);
    irqSet(IRQ_VBLANK, vblank_handler);
    irqEnable(IRQ_VBLANK);
}

void *nds_alloc(size_t size) {
    void *data = memalign(32, size);
    if (data == NULL) {
        fail("Out of memory.");
    }
    return data;
}

/**
 * Allocate as much as possible, but leave some for others.
 */
void *nds_alloc_largest(size_t *size, size_t reserve) {
    void *data = NULL, *other = nds_alloc(reserve);
    while (data == NULL && *size > 0x1000) {
        data = memalign(32, *size);
        if (data == NULL) {
            *size -= 0x1000;
        }
    }
    free(other);
    if (data == NULL) {
        fail("Out of memory.");
    }
    return data;
}

int nds_is_dsi(void) {
    return isDSiMode();
}

void nds_rom_read(uint32_t offset, void *dest, size_t size) {
    if (fseek(sRomFile, offset, SEEK_SET) != 0 || fread(dest, 1, size, sRomFile) == 0) {
        fail("The ROM can't be read.");
    }
}

/**
 * Wait until the start of a VBlank. Being in the middle of one isn't enough, as there may not be
 * much time left.
 */
void nds_wait_vblank(void) {
    uint32_t start = sVBlanks;
    while (sVBlanks == start) {
        swiWaitForIRQ();
    }
}

void nds_flush_range(const void *addr, size_t size) {
    DC_FlushRange(addr, size);
}

uint32_t nds_read_keys(void) {
    scanKeys();
    return keysHeld();
}

uint32_t nds_ticks(void) {
    return cpuGetTiming();
}

int nds_save_read(void *dest, size_t size) {
    FILE *file = sSaveFile[0] ? fopen(sSaveFile, "rb") : NULL;
    int ok = 0;
    if (file != NULL) {
        ok = fread(dest, 1, size, file) == size;
        fclose(file);
    }
    return ok;
}

int nds_save_write(const void *src, size_t size) {
    FILE *file = sSaveFile[0] ? fopen(sSaveFile, "wb") : NULL;
    int ok = 0;
    if (file != NULL) {
        ok = fwrite(src, 1, size, file) == size;
        fclose(file);
    }
    return ok;
}

int nds_enter_critical(void) {
    return enterCriticalSection();
}

void nds_leave_critical(int state) {
    leaveCriticalSection(state);
}

void nds_vram_unlock(void) {
    vramSetPrimaryBanks(VRAM_A_LCD, VRAM_B_LCD, VRAM_C_LCD, VRAM_D_LCD);
    vramSetBankE(VRAM_E_LCD);
    vramSetBankF(VRAM_F_LCD);
    vramSetBankG(VRAM_G_LCD);
}

void nds_vram_lock(void) {
    vramSetPrimaryBanks(VRAM_A_TEXTURE_SLOT0, VRAM_B_TEXTURE_SLOT1, VRAM_C_TEXTURE_SLOT2, VRAM_D_TEXTURE_SLOT3);
    vramSetBankE(VRAM_E_TEX_PALETTE);
    vramSetBankF(VRAM_F_TEX_PALETTE_SLOT4);
    vramSetBankG(VRAM_G_TEX_PALETTE_SLOT5);
}

void nds_dma_copy(const void *src, void *dest, size_t size) {
    dmaCopyWords(3, src, dest, size);
}

void nds_start_audio(void *mixer) {
    fifoSendValue32(FIFO_USER_01, (uint32_t) mixer);
    irqSet(IRQ_IPC_SYNC, nds_audio_update);
    REG_IPC_SYNC = IPC_SYNC_IRQ_ENABLE;
    irqEnable(IRQ_IPC_SYNC);
}

// Tell the ARM7 that the sound channels were updated
void nds_audio_ready(void) {
    IPC_SendSync(1);
}

int main(void) {
    nds_platform_init();
    nds_game_main();
    return 0;
}
