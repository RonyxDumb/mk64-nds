/**
 * Plays the notes of the audio engine on the sound channels of the DS, which takes the place of
 * the audio microcode. The engine itself runs unmodified, in an interrupt.
 */
#include <ultra64.h>
#include <PR/abi.h>
#include <string.h>

#include "audio/internal.h"
#include "audio/synthesis.h"
#include "audio/heap.h"
#include "audio/load.h"
#include "audio/data.h"
#include "audio/seqplayer.h"
#include "audio/port_eu.h"

#include "nds_channels.h"
#include "nds_platform.h"
#include "nds_samples.h"

#define NUM_CHANNELS 16
#define MAX_NOTES 64
#define SOUND_CLOCK 16756991
#define OUTPUT_RATE 26800 // gAudioBufferParameters.frequency
#define WAVE_LENGTH 64

#define CONTROL_ENABLE (1u << 31)
#define CONTROL_PCM16 (1u << 29)
#define CONTROL_ADPCM (2u << 29)
#define CONTROL_LOOP (1u << 27)
#define CONTROL_ONE_SHOT (2u << 27)

extern s32 audio_shut_down_and_reset_step(void);
extern void process_sequences(s32 iterationsRemaining);
extern void func_800CBCB0(u32 arg0);
extern OSMesgQueue *D_800EA3AC, *D_800EA3B0, *D_800EA3B4;

static struct NdsMixer sMixer __attribute__((aligned(32)));
static s8 sNoteChannel[MAX_NOTES]; // channel + 1
static s8 sChannelNote[NUM_CHANNELS]; // note + 1
static u32 sChannelLevel[NUM_CHANNELS];
static u32 sUpdate;
static u8 sSampleHint[MAX_NOTES];
static u8 sWaiting[MAX_NOTES]; // for the sample to be loaded

static void release_channel(int note) {
    if (sNoteChannel[note] != 0) {
        int channel = sNoteChannel[note] - 1;
        sChannelNote[channel] = 0;
        sNoteChannel[note] = 0;
        sMixer.channels[channel].control = 0;
    }
}

static int find_channel(int note, u32 level) {
    int quietest = -1, i;

    for (i = 0; i < NUM_CHANNELS; i++) {
        if (sChannelNote[i] == 0) {
            quietest = i;
            break;
        }
        if (sChannelLevel[i] < level && (quietest < 0 || sChannelLevel[i] < sChannelLevel[quietest])) {
            quietest = i;
        }
    }
    if (quietest >= 0) {
        if (sChannelNote[quietest] != 0) {
            release_channel(sChannelNote[quietest] - 1);
        }
        sNoteChannel[note] = quietest + 1;
        sChannelNote[quietest] = note + 1;
    }
    return quietest;
}

static void update_note(int index) {
    struct Note* note = &gNotes[index];
    struct NoteSubEu* sub = &note->noteSubEu;
    struct NoteSynthesisState* state = &note->synthesisState;
    struct AudioBankSample* sample = NULL;
    struct NdsChannel* channel;
    int isLoop = 1, start = 0, i;
    u32 source = 0, left, right, level, rate, volume, divider, pan;

    if (!sub->enabled) {
        release_channel(index);
        return;
    }
    if (sub->needsInit) {
        sub->needsInit = false;
        state->samplePosInt = 0;
        state->samplePosFrac = 0;
        start = 1;
        sWaiting[index] = 0;
    }

    // Q1.15, relative to the output rate
    rate = sub->resamplingRateFixedPoint << sub->hasTwoAdpcmParts;

    if (!sub->isSyntheticWave) {
        u32 position;

        sample = sub->sound.audioBankSound->sample;
        isLoop = sample->loop->count != 0;
        source = (u32) sample->sampleAddr;
        if (source < 0x01000000) {
            source = (u32) nds_find_sample(source, sample->sampleSize, &sSampleHint[index]);
            if (source == 0) {
                sWaiting[index] |= start;
                release_channel(index);
                return;
            }
            start |= sWaiting[index];
            sWaiting[index] = 0;
        }
        if (!isLoop) {
            // Notes end with their sample
            position = state->samplePosFrac + (rate * 2) * (OUTPUT_RATE / AUDIO_UPDATE_RATE);
            state->samplePosInt += position >> 16;
            state->samplePosFrac = position;
            if (state->samplePosInt >= (s32) sample->loop->end) {
                sub->finished = true;
            }
        }
    }

    left = sub->targetVolLeft;
    right = sub->targetVolRight;
    level = left + right;

    i = sNoteChannel[index] - 1;
    if (i < 0) {
        // Notes without a channel can only be picked up again when they loop
        if ((!start && !isLoop) || (i = find_channel(index, level)) < 0) {
            return;
        }
        start = 1;
    }
    channel = &sMixer.channels[i];
    sChannelLevel[i] = level;

    if (start) {
        if (sub->isSyntheticWave) {
            nds_flush_range(sub->sound.samples, WAVE_LENGTH * sizeof(s16));
            channel->source = (u32) sub->sound.samples;
            channel->loopStart = 0;
            channel->length = WAVE_LENGTH / 2;
        } else {
            channel->source = source;
            // ADPCM data has 8 samples in a word and starts with a header
            channel->loopStart = isLoop ? sample->loop->start / 8 + 1 : 0;
            channel->length = isLoop ? (sample->loop->end - sample->loop->start) / 8 : sample->loop->end / 8 + 1;
        }
        channel->restart++;
    } else if (sub->isSyntheticWave && channel->source != (u32) sub->sound.samples) {
        channel->source = (u32) sub->sound.samples;
        channel->restart++;
    }

    rate = (rate * OUTPUT_RATE) >> 15;
    if (rate < 260) {
        rate = 260;
    }
    channel->timer = -(SOUND_CLOCK / rate);

    // Two centered channels at full volume are 0.707 * 4096 each
    volume = level * 127 * 16 / 5792;
    if (volume < 128) {
        divider = 3;
    } else if (volume < 128 * 4) {
        divider = 2;
        volume >>= 2;
    } else if (volume < 128 * 8) {
        divider = 1;
        volume >>= 3;
    } else {
        divider = 0;
        volume >>= 4;
    }
    if (volume > 127) {
        volume = 127;
    }
    pan = (level != 0) ? right * 127 / level : 64;

    channel->control = CONTROL_ENABLE | (sub->isSyntheticWave ? CONTROL_PCM16 : CONTROL_ADPCM) |
                       (isLoop ? CONTROL_LOOP : CONTROL_ONE_SHOT) | (pan << 16) | (divider << 8) | volume;
}

/**
 * The parts of create_next_audio_frame_task() that aren't about the audio microcode.
 */
static int update_frame(void) {
    OSMesg message;

    gAudioFrameCount++;
    if (osRecvMesg(D_800EA3B0, &message, OS_MESG_NOBLOCK) != -1) {
        gAudioResetPresetIdToLoad = (u8) (u32) message;
        gAudioResetStatus = 5;
    }
    if (gAudioResetStatus != 0) {
        if (audio_shut_down_and_reset_step() == 0) {
            if (gAudioResetStatus == 0) {
                osSendMesg(D_800EA3B4, (OSMesg) (u32) gAudioResetPresetIdToLoad, OS_MESG_NOBLOCK);
            }
            memset(sNoteChannel, 0, sizeof(sNoteChannel));
            memset(sChannelNote, 0, sizeof(sChannelNote));
            for (int i = 0; i < NUM_CHANNELS; i++) {
                sMixer.channels[i].control = 0;
            }
            return 0;
        }
    }
    if (osRecvMesg(D_800EA3AC, &message, OS_MESG_NOBLOCK) != -1) {
        func_800CBCB0((u32) message);
    }
    gAudioRandom = osGetCount() * (gAudioRandom + gAudioFrameCount);
    return 1;
}

/**
 * Called at AUDIO_UPDATE_RATE
 */
void nds_audio_update(void) {
    static int running;
    int i;

    if (sUpdate == 0) {
        running = update_frame();
    }
    if (++sUpdate >= gAudioBufferParameters.updatesPerFrame) {
        sUpdate = 0;
    }
    nds_samples_tick();
    if (running) {
        process_sequences(0);
        for (i = 0; i < gMaxSimultaneousNotes && i < MAX_NOTES; i++) {
            update_note(i);
        }
    }
    nds_flush_range(&sMixer, sizeof(sMixer));
    nds_audio_ready();
}

void nds_audio_init(void) {
    nds_flush_range(&sMixer, sizeof(sMixer));
    nds_start_audio(&sMixer);
}
