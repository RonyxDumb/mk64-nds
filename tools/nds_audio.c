/*
 * Converts the N64 instrument banks and sample tables for the Nintendo DS(i) port.
 *
 * - All bank structures are converted to little endian, so the game can use them as they are.
 *   Envelopes stay big endian, because the game expects that (see BSWAP16).
 * - Samples are converted from VADPCM to the IMA-ADPCM variant that the DS plays in hardware.
 *   Loops are unrolled when they don't fit the 8 sample granularity of the sound channels.
 *
 * Usage: nds_audio <audiobanks in> <audiotables in> <audiobanks out> <audiotables out>
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *data;
    uint32_t size;
} File;

typedef struct {
    uint32_t addr, loopStart, loopEnd, loopCount; // key
    uint32_t outAddr, outStart, outEnd, outSize;
} Sample;

static File banks, tables, out;
static uint8_t *done; // marks converted bank data, as structures are shared
static Sample *samples;
static int numSamples;

static const int indexTable[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static int stepTable[89];

static void fail(const char *msg) {
    fprintf(stderr, "nds_audio: %s\n", msg);
    exit(1);
}

static File read_file(const char *name) {
    File f;
    FILE *fp = fopen(name, "rb");
    if (fp == NULL) {
        fail("can't open input");
    }
    fseek(fp, 0, SEEK_END);
    f.size = ftell(fp);
    rewind(fp);
    f.data = calloc(1, f.size + 16);
    if (fread(f.data, 1, f.size, fp) != f.size) {
        fail("can't read input");
    }
    fclose(fp);
    return f;
}

static void write_file(const char *name, File f) {
    FILE *fp = fopen(name, "wb");
    if (fp == NULL || fwrite(f.data, 1, f.size, fp) != f.size) {
        fail("can't write output");
    }
    fclose(fp);
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t) p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static int16_t be16(const uint8_t *p) {
    return (int16_t) ((p[0] << 8) | p[1]);
}

static void le32(uint8_t *p, uint32_t v) {
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

static void swap(uint8_t *p, int bytes) {
    int i;
    for (i = 0; i < bytes / 2; i++) {
        uint8_t t = p[i];
        p[i] = p[bytes - 1 - i];
        p[bytes - 1 - i] = t;
    }
}

static int clamp16(int v) {
    return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

// Decode N64 VADPCM; book points to big endian data
static int16_t *decode(const uint8_t *in, const uint8_t *book, int count) {
    int order = be32(book), npred = be32(book + 4);
    int frames = (count + 15) / 16, f, i, j, k;
    int16_t *pcm = calloc(frames * 16 + 32, 2);
    int state[8] = { 0 };

    if (order != 2) {
        fail("unexpected book order");
    }
    for (f = 0; f < frames; f++, in += 9) {
        int shift = in[0] >> 4, pred = in[0] & 15;
        const uint8_t *c = book + 8 + (pred < npred ? pred : 0) * 32;
        for (j = 0; j < 2; j++) {
            int ix[8], res[8];
            for (i = 0; i < 8; i++) {
                int b = in[1 + j * 4 + i / 2];
                int n = (i & 1) ? (b & 15) : (b >> 4);
                ix[i] = (n >= 8 ? n - 16 : n) * (1 << shift);
            }
            for (i = 0; i < 8; i++) {
                int64_t acc = (int64_t) be16(c + i * 2) * state[6] + (int64_t) be16(c + 16 + i * 2) * state[7] +
                              (int64_t) ix[i] * 2048;
                for (k = 0; k < i; k++) {
                    acc += (int64_t) be16(c + 16 + (i - 1 - k) * 2) * ix[k];
                }
                res[i] = clamp16((int) (acc >> 11));
            }
            memcpy(state, res, sizeof(state));
            for (i = 0; i < 8; i++) {
                pcm[f * 16 + j * 8 + i] = res[i];
            }
        }
    }
    return pcm;
}

// Encode the DS variant of IMA-ADPCM, choosing the nibble with the smallest error
static void encode(uint8_t *dst, const int16_t *pcm, int count) {
    int value = pcm[0], index = 0, i;
    int delta = abs(pcm[1] - pcm[0]);

    while (index < 88 && stepTable[index] < delta) {
        index++;
    }
    dst[0] = value;
    dst[1] = value >> 8;
    dst[2] = index;
    dst[3] = 0;
    for (i = 0; i < count; i++) {
        int step = stepTable[index], best = 0, bestErr = 1 << 30, bestVal = 0, n;
        for (n = 0; n < 16; n++) {
            int diff = step / 8, v, err;
            if (n & 1) diff += step / 4;
            if (n & 2) diff += step / 2;
            if (n & 4) diff += step;
            v = (n & 8) ? value - diff : value + diff;
            v = v < -32767 ? -32767 : v > 32767 ? 32767 : v;
            err = abs(v - pcm[i]);
            if (err < bestErr) {
                bestErr = err;
                best = n;
                bestVal = v;
            }
        }
        value = bestVal;
        index += indexTable[best & 7];
        index = index < 0 ? 0 : index > 88 ? 88 : index;
        dst[4 + i / 2] |= best << ((i & 1) * 4);
    }
}

static Sample *convert_sample(uint32_t addr, const uint8_t *loop, const uint8_t *book) {
    uint32_t start = be32(loop), end = be32(loop + 4), count = be32(loop + 8);
    uint32_t outStart = 0, outEnd, i;
    int16_t *pcm, *buf;
    Sample *s;

    for (i = 0; i < (uint32_t) numSamples; i++) {
        s = &samples[i];
        if (s->addr == addr && s->loopStart == start && s->loopEnd == end && s->loopCount == count) {
            return s;
        }
    }
    if (addr + (end + 15) / 16 * 9 > tables.size) {
        fail("sample out of bounds");
    }

    pcm = decode(tables.data + addr, book, end);
    if (count != 0 && end > start) {
        uint32_t len = end - start, unrolled = len;
        while (unrolled & 7) {
            unrolled += len;
        }
        // For long loops, losing up to 7 samples is not audible
        if (unrolled > 4096) {
            unrolled = len & ~7;
        }
        outStart = (start + 7) & ~7;
        outEnd = outStart + unrolled;
    } else {
        outEnd = (end + 7) & ~7;
    }
    buf = calloc(outEnd + 8, 2);
    for (i = 0; i < outEnd; i++) {
        if (i < end) {
            buf[i] = pcm[i];
        } else if (count != 0 && end > start) {
            buf[i] = pcm[start + (i - start) % (end - start)];
        }
    }

    samples = realloc(samples, (numSamples + 1) * sizeof(Sample));
    s = &samples[numSamples++];
    *s = (Sample){ addr, start, end, count, out.size, outStart, outEnd, 4 + outEnd / 2 };
    out.data = realloc(out.data, out.size + s->outSize);
    memset(out.data + out.size, 0, s->outSize);
    encode(out.data + out.size, buf, outEnd);
    out.size += s->outSize;
    free(pcm);
    free(buf);
    return s;
}

static int visit(uint32_t offset) {
    if (offset >= banks.size) {
        fail("bank data out of bounds");
    }
    if (done[offset]) {
        return 0;
    }
    done[offset] = 1;
    return 1;
}

static void convert_sound(uint8_t *sound, uint32_t base, uint32_t table) {
    uint32_t ptr = be32(sound);
    uint8_t *p, *loop, *book;
    Sample *s;

    swap(sound, 4);
    swap(sound + 4, 4);
    if (ptr == 0 || !visit(base + ptr)) {
        return;
    }
    p = banks.data + base + ptr;
    loop = banks.data + base + be32(p + 8);
    book = banks.data + base + be32(p + 12);
    s = convert_sample(table + be32(p + 4), loop, book);

    // The loop is only shared between copies of the same sample
    p[1] = 0;
    le32(p + 4, s->outAddr - 0x10000000);
    swap(p + 8, 4);
    swap(p + 12, 4);
    le32(p + 16, s->outSize);
    if (visit(loop - banks.data)) {
        uint32_t count = be32(loop + 8);
        le32(loop, s->outStart);
        le32(loop + 4, s->outEnd);
        le32(loop + 8, count);
        le32(loop + 12, 0);
    }
}

int main(int argc, char **argv) {
    int count, i, j;
    uint8_t *header;
    File original;

    if (argc != 5) {
        fail("expected 4 arguments");
    }
    banks = read_file(argv[1]);
    tables = read_file(argv[2]);
    done = calloc(1, banks.size + 16);
    original = read_file(argv[1]);

    for (i = 0; i < 89; i++) {
        static const int first[] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
            50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371,
            408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272,
            2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
            12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
        stepTable[i] = first[i];
    }

    count = be16(banks.data + 2);
    if (be16(tables.data + 2) != count) {
        fail("table count mismatch");
    }

    // The new table keeps its header, but all entries point to the same data
    out.size = (4 + count * 8 + 15) & ~15;
    out.data = calloc(1, out.size);
    memcpy(out.data, tables.data, 4);
    swap(out.data, 2);
    swap(out.data + 2, 2);

    header = original.data + 4;
    swap(banks.data, 2);
    swap(banks.data + 2, 2);
    for (i = 0; i < count; i++) {
        uint32_t bank = be32(header + i * 8), len = be32(header + i * 8 + 4), table;
        uint32_t numInstruments, numDrums, base;
        const uint8_t *entry = tables.data + 4 + i * 8;

        swap(banks.data + 4 + i * 8, 4);
        swap(banks.data + 8 + i * 8, 4);
        if (be32(entry + 4) == 0) { // alias
            entry = tables.data + 4 + be32(entry) * 8;
        }
        table = be32(entry);
        // Sample offsets are biased by 0x10000000, see convert_sound
        le32(out.data + 4 + i * 8, 0x10000000);
        le32(out.data + 8 + i * 8, 0x10);
        if (len == 0 || !visit(bank)) {
            continue;
        }

        numInstruments = be32(banks.data + bank);
        numDrums = be32(banks.data + bank + 4);
        for (j = 0; j < 4; j++) {
            swap(banks.data + bank + j * 4, 4);
        }

        // The game skips this header, all pointers are relative to what follows
        base = bank + 0x10;
        if (numDrums > 0) {
            uint32_t drums = be32(banks.data + base);
            for (j = 0; j < (int) numDrums && drums != 0; j++) {
                uint8_t *ptr = banks.data + base + drums + j * 4;
                uint32_t drum = be32(ptr);
                swap(ptr, 4);
                if (drum != 0 && visit(base + drum)) {
                    uint8_t *d = banks.data + base + drum;
                    convert_sound(d + 4, base, table);
                    swap(d + 12, 4);
                }
            }
        }
        swap(banks.data + base, 4);
        for (j = 0; j < (int) numInstruments; j++) {
            uint8_t *ptr = banks.data + base + 4 + j * 4;
            uint32_t inst = be32(ptr);
            swap(ptr, 4);
            if (inst != 0 && visit(base + inst)) {
                uint8_t *d = banks.data + base + inst;
                swap(d + 4, 4);
                convert_sound(d + 8, base, table);
                convert_sound(d + 16, base, table);
                convert_sound(d + 24, base, table);
            }
        }
    }

    write_file(argv[3], banks);
    write_file(argv[4], out);
    printf("%d samples, %u -> %u bytes\n", numSamples, tables.size, out.size);
    return 0;
}
