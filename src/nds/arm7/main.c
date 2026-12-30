#include <nds.h>

#include "nds_channels.h"

static struct NdsMixer *mixer;
static uint32_t restarts[16];
static volatile bool exiting;

static void play_channels(void) {
    for (int i = 0; i < 16; i++) {
        const struct NdsChannel *channel = &mixer->channels[i];

        if (channel->control == 0) {
            SCHANNEL_CR(i) = 0;
            continue;
        }

        if (channel->restart != restarts[i]) {
            restarts[i] = channel->restart;
            SCHANNEL_CR(i) = 0;
            SCHANNEL_SOURCE(i) = channel->source;
            SCHANNEL_REPEAT_POINT(i) = channel->loopStart;
            SCHANNEL_LENGTH(i) = channel->length;
            SCHANNEL_TIMER(i) = channel->timer;
            SCHANNEL_CR(i) = channel->control;
        } else if (SCHANNEL_CR(i) & SCHANNEL_ENABLE) {
            SCHANNEL_TIMER(i) = channel->timer;
            SCHANNEL_CR(i) = channel->control;
        }
    }
}

// Ask the ARM9 to update the music, which then answers by the same way
static void request_update(void) {
    if (mixer != NULL) {
        IPC_SendSync(0);
    }
}

static void vcount_handler(void) {
    inputGetAndSend();
}

static void power_button(void) {
    exiting = true;
}

int main(int argc, char *argv[]) {
    enableSound();
    readUserSettings();
    ledBlink(0);
    touchInit();
    irqInit();
    fifoInit();
    installSoundFIFO();
    installSystemFIFO();
    if (isDSiMode()) {
        installCameraFIFO();
    }
    setPowerButtonCB(power_button);
    initClockIRQTimer(3);

    SetYtrigger(80);
    irqSet(IRQ_VCOUNT, vcount_handler);
    irqSet(IRQ_IPC_SYNC, play_channels);
    irqEnable(IRQ_VBLANK | IRQ_VCOUNT | IRQ_IPC_SYNC);
    REG_IPC_SYNC = IPC_SYNC_IRQ_ENABLE;

    while (!exiting) {
        if (mixer == NULL && fifoCheckValue32(FIFO_USER_01)) {
            mixer = (struct NdsMixer *) fifoGetValue32(FIFO_USER_01);
            enableSound();
            timerStart(0, ClockDivider_64, TIMER_FREQ_64(AUDIO_UPDATE_RATE), request_update);
        }
        if ((REG_KEYINPUT & (KEY_SELECT | KEY_START | KEY_L | KEY_R)) == 0) {
            exiting = true;
        }
        swiWaitForVBlank();
    }
    return 0;
}
