/**
 * The functions of libultra that the game uses, without threads and N64 hardware.
 */
#include <ultra64.h>
#include <PR/os.h>
// The declarations of <strings.h> conflict with those of libultra
void* memset(void* dest, int value, size_t size);
void* memcpy(void* dest, const void* src, size_t size);
void* memmove(void* dest, const void* src, size_t size);
int memcmp(const void* a, const void* b, size_t size);


#include "nds_platform.h"

u32 osTvType;
u32 osResetType;
u32 osMemSize;
u32 osRomBase;
u64 osClockRate = 62500000;
s32 osAppNmiBuffer[16];

void bzero(void* dest, size_t size) {
    memset(dest, 0, size);
}

void bcopy(const void* src, void* dest, size_t size) {
    memmove(dest, src, size);
}

/*
 * Message queues. Nothing can be waited for without threads, so these never block.
 */

void osCreateMesgQueue(OSMesgQueue* mq, OSMesg* msg, s32 count) {
    mq->validCount = 0;
    mq->first = 0;
    mq->msgCount = count;
    mq->msg = msg;
}

s32 osSendMesg(OSMesgQueue* mq, OSMesg msg, s32 flag) {
    int state = nds_enter_critical();
    s32 result = -1;

    if (mq->validCount < mq->msgCount) {
        mq->msg[(mq->first + mq->validCount) % mq->msgCount] = msg;
        mq->validCount++;
        result = 0;
    }
    nds_leave_critical(state);
    return result;
}

s32 osRecvMesg(OSMesgQueue* mq, OSMesg* msg, s32 flag) {
    extern OSMesgQueue* D_800EA3B4;
    s32 result = -1;
    int state;

    // The game has to wait for resets of the audio engine, which happen in an interrupt. Everything
    // else that it waits for is already done, as DMA isn't asynchronous.
    if (flag == OS_MESG_BLOCK && mq == D_800EA3B4) {
        int tries = 120;
        while (((volatile OSMesgQueue*) mq)->validCount == 0 && tries-- > 0) {
            nds_wait_vblank();
        }
    }

    state = nds_enter_critical();

    if (mq->validCount > 0) {
        if (msg != NULL) {
            *msg = mq->msg[mq->first];
        }
        mq->first = (mq->first + 1) % mq->msgCount;
        mq->validCount--;
        result = 0;
    }
    nds_leave_critical(state);
    return result;
}

void osSetEventMesg(OSEvent e, OSMesgQueue* mq, OSMesg msg) {
}

/*
 * Caches: memory is only shared with the ARM7 for audio, which is handled there
 */

void osInvalDCache(void* addr, size_t size) {
}

void osInvalICache(void* addr, size_t size) {
}

void osWritebackDCache(void* addr, size_t size) {
}

void osWritebackDCacheAll(void) {
}

/*
 * Time, in units of the N64 counter at 46.875 MHz
 */

u32 osGetCount(void) {
    return (u32) (((u64) nds_ticks() * 2932031) >> 21);
}

OSTime osGetTime(void) {
    static u32 last, high;
    int state = nds_enter_critical();
    u32 ticks = nds_ticks();
    u64 now;

    if (ticks < last) {
        high++;
    }
    last = ticks;
    now = ((u64) high << 32) | ticks;
    nds_leave_critical(state);
    return now + (now * 834879 >> 21);
}

void osSetTime(OSTime time) {
}

/*
 * Video and audio output, which have their own implementation
 */

void osViBlack(u8 active) {
}

void osViSwapBuffer(void* buffer) {
}

void osViSetSpecialFeatures(u32 features) {
}

void rmonPrintf(const char* format, ...) {
}

s32 osAiSetFrequency(u32 frequency) {
    return frequency;
}

u32 osAiGetLength(void) {
    return 0;
}

s32 osAiSetNextBuffer(void* buffer, u32 size) {
    return 0;
}

/*
 * Controllers
 */

s32 osContInit(OSMesgQueue* mq, u8* controllerBits, OSContStatus* status) {
    int i;

    *controllerBits = 1;
    for (i = 0; i < 4; i++) {
        status[i].type = CONT_TYPE_NORMAL;
        status[i].status = 0;
        status[i].errnum = (i == 0) ? 0 : CONT_NO_RESPONSE_ERROR;
    }
    return 0;
}

s32 osContStartReadData(OSMesgQueue* mq) {
    osSendMesg(mq, NULL, OS_MESG_NOBLOCK);
    return 0;
}

// Move the stick over a few frames, so that short presses give more control
static s8 move_stick(s8 current, int direction) {
    int target = direction * 80, step = (direction == 0 || current * direction < 0) ? 80 : 30;

    if (current < target) {
        return (current + step > target) ? target : current + step;
    }
    return (current - step < target) ? target : current - step;
}

void osContGetReadData(OSContPad* pads) {
    static const struct {
        u16 key, button;
    } buttons[] = {
        { NDS_KEY_A, A_BUTTON },     { NDS_KEY_B, B_BUTTON },   { NDS_KEY_START, START_BUTTON },
        { NDS_KEY_SELECT, L_TRIG },  { NDS_KEY_L, Z_TRIG },     { NDS_KEY_R, R_TRIG },
        { NDS_KEY_X, U_CBUTTONS },   { NDS_KEY_Y, R_CBUTTONS },
    };
    static s8 stickX, stickY;
    u32 keys = nds_read_keys();
    int i;

    memset(pads, 0, sizeof(OSContPad) * 4);
    for (i = 0; i < 8; i++) {
        if (keys & buttons[i].key) {
            pads[0].button |= buttons[i].button;
        }
    }
    stickX = move_stick(stickX, !!(keys & NDS_KEY_RIGHT) - !!(keys & NDS_KEY_LEFT));
    stickY = move_stick(stickY, !!(keys & NDS_KEY_UP) - !!(keys & NDS_KEY_DOWN));
    pads[0].stick_x = stickX;
    pads[0].stick_y = stickY;
    for (i = 1; i < 4; i++) {
        pads[i].errno = CONT_NO_RESPONSE_ERROR;
    }
}

/*
 * EEPROM, stored in a file
 */

static u8 sEeprom[512];
static int sEepromLoaded;

static void load_eeprom(void) {
    if (!sEepromLoaded) {
        sEepromLoaded = 1;
        if (!nds_save_read(sEeprom, sizeof(sEeprom))) {
            memset(sEeprom, 0, sizeof(sEeprom));
        }
    }
}

s32 osEepromProbe(OSMesgQueue* mq) {
    return EEPROM_TYPE_4K;
}

s32 osEepromLongRead(OSMesgQueue* mq, u8 address, u8* buffer, int size) {
    load_eeprom();
    if (address * 8 + size > sizeof(sEeprom)) {
        return -1;
    }
    memcpy(buffer, sEeprom + address * 8, size);
    return 0;
}

s32 osEepromLongWrite(OSMesgQueue* mq, u8 address, u8* buffer, int size) {
    load_eeprom();
    if (address * 8 + size > sizeof(sEeprom)) {
        return -1;
    }
    if (memcmp(sEeprom + address * 8, buffer, size) != 0) {
        memcpy(sEeprom + address * 8, buffer, size);
        nds_save_write(sEeprom, sizeof(sEeprom));
    }
    return 0;
}

/*
 * The Controller Pak isn't supported, so there's never one inserted
 */

s32 osPfsIsPlug(OSMesgQueue* mq, u8* pattern) {
    *pattern = 0;
    return 0;
}

s32 osPfsInit(OSMesgQueue* mq, OSPfs* pfs, int channel) {
    return PFS_ERR_NOPACK;
}

s32 osPfsAllocateFile(OSPfs* pfs, u16 company, u32 game, u8* name, u8* ext, int size, s32* file) {
    return PFS_ERR_NOPACK;
}

s32 osPfsFindFile(OSPfs* pfs, u16 company, u32 game, u8* name, u8* ext, s32* file) {
    return PFS_ERR_NOPACK;
}

s32 osPfsDeleteFile(OSPfs* pfs, u16 company, u32 game, u8* name, u8* ext) {
    return PFS_ERR_NOPACK;
}

s32 osPfsReadWriteFile(OSPfs* pfs, s32 file, u8 flag, int offset, int size, u8* buffer) {
    return PFS_ERR_NOPACK;
}

s32 osPfsFileState(OSPfs* pfs, s32 file, OSPfsState* state) {
    return PFS_ERR_NOPACK;
}

s32 osPfsFreeBlocks(OSPfs* pfs, s32* bytes) {
    return PFS_ERR_NOPACK;
}

s32 osPfsNumFiles(OSPfs* pfs, s32* max, s32* used) {
    return PFS_ERR_NOPACK;
}
