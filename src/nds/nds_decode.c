/**
 * C versions of the decompressors, which are assembly on the N64.
 */
#include <ultra64.h>
#include <decode.h>

#include "nds_platform.h"

#include "../../tools/libtkmk00.c"

static u32 read_u32(const u8* data) {
    return (data[0] << 24) | (data[1] << 16) | (data[2] << 8) | data[3];
}

__attribute__((section(".itcm"), noinline)) static void decode(const u8* in, u8* out) {
    const u8 *flags = in + 16, *pairs = in + read_u32(in + 8), *raw = in + read_u32(in + 12);
    u8* start = out;
    u8* end = out + read_u32(in + 4);
    u32 bits = 0;
    int count = 0;

    while (out < end) {
        if (count == 0) {
            bits = *flags++ << 24;
            count = 8;
        }
        if (bits & 0x80000000) {
            *out++ = *raw++;
        } else {
            const u8* from = out - (((pairs[0] & 15) << 8) | pairs[1]) - 1;
            int length = (pairs[0] >> 4) + 3;
            pairs += 2;
            while (length-- > 0 && out < end) {
                *out++ = *from++;
            }
        }
        bits <<= 1;
        count--;
    }
    (void) start;
}

void mio0decode(u8* arg0, u8* arg1) {
    decode(arg0, arg1);
    nds_texture_changed(arg1, MIO0_SIZE(arg0));
}

void func_80040030(u8* arg0, u8* arg1) {
    mio0decode(arg0, arg1);
}

/**
 * The original first compresses ghosts to an intermediate format, which mio0encode() reorders.
 * Here, mio0encode() does all of the work.
 */
s32 func_80040174(void* input, s32 size, s32 output) {
    memcpy((void*) output, input, size);
    return size;
}

/**
 * Returns the compressed size.
 */
s32 mio0encode(s32 input, s32 size, s32 output) {
    const u8* in = (const u8*) input;
    u8* out = (u8*) output;
    // Both share a buffer, and grow from opposite ends
    u8 *pairs = nds_scratch(0x8000 + 0x1000 * 4), *raw = pairs + 0x8000;
    s16* head = (s16*) raw;
    s16* prev = head + 0x1000; // for the last 0x1000 positions, which is how far copies can go back
    s32 pos = 0, flag = 0, numPairs = 0, numRaw = 0, i, offset;

    if (size > 0x7FFF) {
        size = 0x7FFF;
    }
    for (i = 0; i < 0x1000; i++) {
        head[i] = -1;
    }
    for (i = 0; i < (size + 7) / 8; i++) {
        out[16 + i] = 0;
    }
    while (pos < size) {
        s32 best = 0, bestFrom = 0, candidate = -1, tries = 64, step;

        if (pos + 2 < size) {
            candidate = head[(in[pos] ^ (in[pos + 1] << 4) ^ (in[pos + 2] << 7)) & 0xFFF];
        }
        while (candidate >= 0 && pos - candidate <= 0x1000 && tries-- > 0) {
            s32 length = 0;
            while (length < 18 && pos + length < size && in[candidate + length] == in[pos + length]) {
                length++;
            }
            if (length > best) {
                best = length;
                bestFrom = candidate;
            }
            candidate = prev[candidate & 0xFFF];
        }
        if (best >= 3) {
            offset = pos - bestFrom - 1;
            pairs[numPairs++] = ((best - 3) << 4) | (offset >> 8);
            pairs[numPairs++] = offset;
            step = best;
        } else {
            out[16 + flag / 8] |= 0x80 >> (flag % 8);
            raw[-++numRaw] = in[pos];
            step = 1;
        }
        flag++;
        while (step-- > 0) {
            if (pos + 2 < size) {
                s32 key = (in[pos] ^ (in[pos + 1] << 4) ^ (in[pos + 2] << 7)) & 0xFFF;
                prev[pos & 0xFFF] = head[key];
                head[key] = pos;
            }
            pos++;
        }
    }

    offset = (16 + (flag + 7) / 8 + 3) & ~3;
    memcpy(out, "MIO0", 4);
    write_u32_be(out + 4, size);
    write_u32_be(out + 8, offset);
    write_u32_be(out + 12, offset + numPairs);
    memcpy(out + offset, pairs, numPairs);
    for (i = 0; i < numRaw; i++) {
        out[offset + numPairs + i] = raw[-1 - i];
    }
    return offset + numPairs + numRaw;
}

void tkmk00decode(u32* in, u8* tmp, u16* out, s32 alphaColor) {
    const u8* header = (const u8*) in;
    int count = ((header[8] << 8) | header[9]) * ((header[10] << 8) | header[11]), i;

    tkmk00_decode((u8*) in, tmp, (u8*) out, alphaColor);
    for (i = 0; i < count; i++) {
        out[i] = __builtin_bswap16(out[i]);
    }
    nds_texture_changed(out, count * 2);
}
