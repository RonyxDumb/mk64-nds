/**
 * Faster version of the TKMK00 decoder in tools/libtkmk00.c, with native 16-bit colors as output.
 */
struct TkmkStream {
    const u8* ptr;
    u32 word;    // or byte, when packed
    u32 bits;    // number of bits left
    u8 packed;   // compressed with RLE
    u8 literal;
};

struct TkmkState {
    struct TkmkStream streams[8];
    const u8* in;
    u32 flags, offset;
    u16 tree[2][0x40];
    s32 nextNode;
};

static inline u32 tkmk_u32(const u8* p) {
    return ((u32) p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static inline __attribute__((always_inline)) u32 tkmk_bit(struct TkmkStream* s) {
    u32 bits = s->bits, bit;

    if (!s->packed) {
        if (bits == 0) {
            s->ptr += 4;
            s->word = tkmk_u32(s->ptr);
            bits = 32;
        }
        s->bits = --bits;
        return (s->word >> bits) & 1;
    }
    if (bits == 0) {
        u32 count = s->ptr[0];
        s->literal = count >> 7;
        bits = (s->literal ? (count & 0x7F) + 1 : count + 3) * 8;
        s->word = s->ptr[1];
        s->ptr += 2;
    }
    s->bits = --bits;
    bit = (s->word >> (bits & 7)) & 1;
    if ((bits & 7) == 0 && bits != 0 && s->literal) {
        s->word = *s->ptr++;
    }
    return bit;
}

static inline u32 tkmk_flags(struct TkmkState* t, u32 count) {
    u32 value = t->flags >> (32 - count), end = t->offset + count;

    if (end < 32) {
        t->flags <<= count;
        t->offset = end;
    } else {
        u32 word = tkmk_u32(t->in);
        t->in += 4;
        end -= 32;
        t->offset = end;
        if (end == 0) {
            t->flags = word;
        } else {
            value |= word >> (32 - end);
            t->flags = word << end;
        }
    }
    return value;
}

static u32 tkmk_read_tree(struct TkmkState* t) {
    u32 value = 0;
    int i;

    if (tkmk_bit(&t->streams[0])) {
        u32 node = t->nextNode++, child;
        child = tkmk_read_tree(t);
        if (node < 0x40) {
            t->tree[0][node] = child;
        }
        child = tkmk_read_tree(t);
        if (node < 0x40) {
            t->tree[1][node] = child;
        }
        return node;
    }
    for (i = 0; i < 5; i++) {
        value = value * 2 + tkmk_bit(&t->streams[0]);
    }
    return value;
}

static inline s32 tkmk_symbol(struct TkmkState* t, u32 node) {
    while (node >= 0x20) {
        node = t->tree[tkmk_bit(&t->streams[0])][node & 0x3F];
    }
    return node;
}

static inline s32 tkmk_delta(s32 guess, s32 code) {
    if (guess >= 0x10) {
        if ((0x1F - guess) * 2 < code) {
            return 0x1F - code;
        }
    } else if (guess * 2 < code) {
        return code;
    }
    return (code & 1) ? guess + (code >> 1) + 1 : guess - (code >> 1);
}

static inline s32 tkmk_clamp(s32 x) {
    return (x < 0) ? 0 : (x > 0x1F) ? 0x1F : x;
}

static void tkmk_decode(const u8* in, u8* counts, u16* out, s32 alpha) {
    struct TkmkState t;
    u16 recent[0x40];
    u32 head = 0, color = 0, root;
    int width = (in[8] << 8) | in[9], height = (in[10] << 8) | in[11], row, col, i;

    memset(recent, 0xFF, sizeof(recent));
    memset(out, 0, width * height * 2);
    memset(counts, 0, width * height);
    for (i = 0; i < 8; i++) {
        struct TkmkStream* s = &t.streams[i];
        s->packed = (in[6] >> i) & 1;
        s->ptr = in + tkmk_u32(in + 12 + i * 4) - (s->packed ? 0 : 4);
        s->bits = 0;
        s->literal = 0;
    }
    t.offset = 0;
    t.flags = tkmk_u32(in + 0x2C);
    t.in = in + 0x30;
    t.nextNode = 0x20;
    root = tkmk_read_tree(&t);

    for (row = 0; row < height; row++) {
        for (col = 0; col < width; col++, out++, counts++) {
            if (*out != 0) {
                color = *out;
                if (alpha == (s32) (color & 0xFFFE)) {
                    color &= 0xFFFE;
                    *out = color;
                }
                continue;
            }
            if (!tkmk_bit(&t.streams[counts[0] + 1])) {
                *out = color;
                continue;
            }
            if (tkmk_flags(&t, 1)) {
                s32 a = tkmk_symbol(&t, root), b = tkmk_symbol(&t, root), c = tkmk_symbol(&t, root);
                u32 up = (row != 0) ? out[-width] : 0, left = (row != 0 || col != 0) ? out[-1] : 0;
                s32 guess = (((up >> 6) & 31) + ((left >> 6) & 31)) / 2, change;

                a = tkmk_delta(guess, a);
                change = a - guess;
                b = tkmk_delta(tkmk_clamp(change + (s32) ((up >> 11) + (left >> 11)) / 2), b);
                c = tkmk_delta(tkmk_clamp(change + (s32) (((up >> 1) & 31) + ((left >> 1) & 31)) / 2), c);
                color = (b << 11) | (a << 6) | (c << 1);
                if ((s32) color != alpha) {
                    color |= 1;
                }
                head = (head - 1) & 0x3F;
                recent[head] = color;
            } else {
                u32 index = tkmk_flags(&t, 6);
                color = recent[(head + index) & 0x3F];
                for (; index > 0; index--) {
                    recent[(head + index) & 0x3F] = recent[(head + index - 1) & 0x3F];
                }
                recent[head] = color;
            }
            *out = color;
            if (col < width - 1) {
                counts[1]++;
            }
            if (col < width - 2) {
                counts[2]++;
            }
            if (row < height - 1) {
                if (col != 0) {
                    counts[width - 1]++;
                }
                counts[width]++;
                if (col < width - 1) {
                    counts[width + 1]++;
                }
                if (row < height - 2) {
                    counts[2 * width]++;
                }
            }
            if (tkmk_flags(&t, 1)) {
                u16* line = out;

                for (;;) {
                    u32 step = tkmk_flags(&t, 2);
                    if (step == 0) {
                        if (!tkmk_flags(&t, 1)) {
                            break;
                        }
                        line += tkmk_flags(&t, 1) ? 2 : -2;
                    } else if (step == 1) {
                        line--;
                    } else if (step == 3) {
                        line++;
                    }
                    line += width;
                    *line = color | 1;
                }
            }
        }
    }
}
