/**
 * Runs the F3DEX display lists of the game on the DS 3D hardware.
 *
 * The matrix, vertices and triangles are transformed by the geometry engine; this file translates
 * the state of the RSP and RDP. A few things to know:
 *
 * - Clip coordinates may be scaled without changing where something is on screen, but the depth
 *   buffer uses W. Everything that is drawn without depth on the N64 uses this to be layered in
 *   front of (or behind) the scene in drawing order.
 * - The color combiner is evaluated with texel and shade set to 0 and 1. This gives the vertex
 *   color and the texture palette that result in the same image, for combiners that are linear.
 * - Textures are converted when they are used first, and are kept in VRAM until space is needed.
 */
#include <ultra64.h>
#include <PR/gbi.h>
#include <string.h>

#include "nds_platform.h"
#include "nds_gx.h"

#define ITCM __attribute__((section(".itcm"), noinline))
#define DTCM __attribute__((section(".dtcm.bss")))

#define SCREEN_W 320
#define SCREEN_H 240

// Scale of the W coordinate for the scene, in 20.12
#define SCENE_SCALE 2048
// W of layers in front of the scene, which is never closer than this
#define FRONT_LAYER 3000
// W of layers behind the scene
#define BACK_LAYER (4090 << 12)

#define SEGMENT(addr) ((void*) (sSegments[((u32) (addr) >> 24) & 0xF] + ((u32) (addr) & 0xFFFFFF)))

/*
 * State
 */

struct Tile {
    u8 fmt, siz, palette, shiftS, shiftT, maskS, maskT, cms, cmt;
    u16 line, tmem;
    u16 uls, ult, lrs, lrt;
};

struct Load {
    const u8* addr;
    u16 tmem;
    u16 stride; // in bytes, or 0 if it's the same as the line of the tile
};

struct CachedVertex {
    const Vtx* vtx;
    u16 color;
    s16 s, t;
    u8 lit;
};

static u32 sSegments[16];

static DTCM struct CachedVertex sVertices[32];
static DTCM s32 sHwMatrix[4][4];

static s32 sModelview[11][4][4];
static s32 sProjection[4][4];
static s32 sMvp[4][4];
static int sMatrixDepth;

static u32 sGeometryMode, sOtherModeH, sOtherModeL;
static u32 sCombine0, sCombine1;
static u32 sPrimColor, sEnvColor, sFogColor, sFillColor;
static u16 sFogMul, sFogOffset;
static s32 sFogA, sFogB; // Z / W = A + B / W, in 16.16

static struct Tile sTiles[8];
static struct Load sLoads[8];
static int sNextLoad;
static const u16* sTlut[16];
static u32 sTextureScaleS, sTextureScaleT;
static int sTextureTile, sTextureOn;
static const u8* sImage;
static int sImageSiz, sImageWidth;

static u32 sColorImage, sDepthImage;

// Images are drawn as many small rectangles, which are combined to one. The parts of the source
// that are loaded for it are described by the tile and load.
static struct Tile sImageTile;
static struct Load sImageLoad;
static struct {
    int active, tile;
    int x, y, width, height; // on screen, in pixels
    const u8* source;
    int stride;
} sImageRect;

static struct {
    s8 dir[3];
    u8 col[3];
} sLights[8];
static int sNumLights;
static s32 sModelLights[8][3];

static struct {
    s16 x0, y0, x1, y1;
} sScissor, sViewport;

static int sDepthSeen;      // whether anything was drawn with depth since it was cleared
static s32 sFrontLayer, sBackLayer;
static int sPolyId;
static u32 sFrame;

enum {
    DIRTY_MATRIX = 1,   // sMvp has to be calculated
    DIRTY_TRANSFORM = 2, // the hardware matrix has to be loaded
    DIRTY_MATERIAL = 4,
    DIRTY_LIGHTS = 8,
    DIRTY_ALL = 15,
};
static u32 sDirty;
static u32 sLoadedMode; // what the hardware matrix is for, or 0 if it has to be loaded again
static int sInTriangles;

/*
 * Material: the result of the texture and combiner state
 */
static DTCM struct {
    u32 teximage, palette;
    u32 polyAttr;
    u16 uniformColor;
    u8 useShade, plainShade, textured, alphaFromShade;
    s16 base[3], slope[3]; // color = base + slope * shade / 256
    s32 scaleS, scaleT, offsetS, offsetT;
    s16 alpha0, alpha1;
    int hidden;
    int lastAlpha;
    int needsId;
} sMat;

/*
 * Texture cache
 */

#define TEX_PAGE_SIZE 0x4000
#define TEX_PAGES 32
#define MAX_TEXTURES 1024
#define TEX_HASH 256

struct Texture {
    const u8* addr;
    u32 key1, key2, key3; // format, size and palette layout
    u32 serial;           // different each time the entry is used
    u32 sample;           // checksum of a few words, to notice changes
    u32 lastFrame, checkedFrame;
    u32 bytes;
    struct Texture* next;
    u16 vram; // in units of 8 bytes
    u8 page, used;
};

static struct Texture sTextures[MAX_TEXTURES];
static u32 sTextureSerial;
static int sNumTextures; // number of entries of sTextures that have been in use
static struct Texture *sFreeTextures, *sRetiredTextures;
static u32 sTextureBlocks[128]; // blocks of 4 KB in RAM that textures were loaded from
static u32 sFailedSize; // textures from this size on didn't fit in the current frame
static struct Texture* sTextureHash[TEX_HASH];
static struct {
    u8 class; // log2 of the slot size, or 0 when free
    u8 pages; // number of pages taken, only in the first
    u8 taken; // part of the previous page
    u16 count; // number of slots in use
    u32 lastFrame;
    u32 slots[8]; // bitmap of the slots in use
} sPages[TEX_PAGES];

// Palette memory has large slots for 256 colors and small ones for up to 32
#define LARGE_PALETTES 128
#define SMALL_PALETTES 512

struct Palette {
    u32 hash1, hash2;
    u32 lastFrame;
};

static struct Palette sPalettes[LARGE_PALETTES + SMALL_PALETTES];

// Data that is copied to VRAM during the next VBlank
#define STAGING_SIZE_DS 0x14000
#define STAGING_SIZE_DSI 0x60000
#define MAX_UPLOADS 512

static u8* sStaging;
static u32 sStagingUsed, sStagingSize;
static struct {
    u32 src, dest, size;
} sUploads[MAX_UPLOADS];
static int sNumUploads;

/**
 * Copy new textures to VRAM. Memory that is used by the image on screen is never written,
 * so this may be done during any VBlank.
 */
static void flush_uploads(void) {
    int i = 0;

    while (i < sNumUploads) {
        u32 total = 0;

        nds_flush_range(sStaging, sStagingUsed);
        nds_wait_vblank();
        nds_vram_unlock();
        while (i < sNumUploads && total < 0x1C000) {
            nds_dma_copy(sStaging + sUploads[i].src, (void*) sUploads[i].dest, sUploads[i].size);
            total += sUploads[i].size;
            i++;
        }
        nds_vram_lock();
    }
    sNumUploads = 0;
    sStagingUsed = 0;
}

static void* queue_upload(u32 dest, u32 size) {
    void* data;

    size = (size + 31) & ~31;
    if (sStagingUsed + size > sStagingSize || sNumUploads == MAX_UPLOADS) {
        flush_uploads();
    }
    data = sStaging + sStagingUsed;
    sUploads[sNumUploads].src = sStagingUsed;
    sUploads[sNumUploads].dest = dest;
    sUploads[sNumUploads].size = size;
    sNumUploads++;
    sStagingUsed += size;
    return data;
}

// Whether memory was last used too recently to be written
static int in_use(u32 lastFrame) {
    return lastFrame + 1 >= sFrame && sFrame > 1;
}

static void free_slot(struct Texture* tex) {
    int page = tex->page, slot = ((tex->vram << 3) - page * TEX_PAGE_SIZE) >> sPages[page].class;

    if (sPages[page].slots[slot >> 5] & (1u << (slot & 31))) {
        sPages[page].slots[slot >> 5] &= ~(1u << (slot & 31));
        sPages[page].count--;
    }
    sFailedSize = 0xFFFFFFFF;
}

static void take_slot(struct Texture* tex, int page, int slot) {
    sPages[page].slots[slot >> 5] |= 1u << (slot & 31);
    sPages[page].count++;
    tex->page = page;
    tex->vram = (page * TEX_PAGE_SIZE + (slot << sPages[page].class)) >> 3;
}

static void unlink_texture(struct Texture* tex) {
    struct Texture** link = &sTextureHash[((u32) tex->addr >> 5) % TEX_HASH];

    while (*link != NULL && *link != tex) {
        link = &(*link)->next;
    }
    if (*link != NULL) {
        *link = tex->next;
    }
}

static void remove_texture(struct Texture* tex) {
    if (tex->used == 1) {
        unlink_texture(tex);
    }
    free_slot(tex);
    tex->used = 0;
    tex->next = sFreeTextures;
    sFreeTextures = tex;
}

/**
 * Keep the slot until it's no longer shown, but don't find the texture again.
 */
static void retire_texture(struct Texture* tex) {
    unlink_texture(tex);
    if (in_use(tex->lastFrame)) {
        tex->used = 2;
        tex->next = sRetiredTextures;
        sRetiredTextures = tex;
    } else {
        tex->used = 2;
        remove_texture(tex);
    }
}

static void free_retired_textures(void) {
    struct Texture** link = &sRetiredTextures;

    while (*link != NULL) {
        struct Texture* tex = *link;
        if (in_use(tex->lastFrame)) {
            link = &tex->next;
        } else {
            *link = tex->next;
            remove_texture(tex);
        }
    }
}

void nds_texture_changed(const void* addr, size_t size) {
    const u8* start = addr;
    u32 block = ((u32) start & 0xFFFFFF) >> 12, last = (((u32) start + size - 1) & 0xFFFFFF) >> 12;
    int i;

    if (size == 0) {
        return;
    }
    while (!(sTextureBlocks[block >> 5] & (1u << (block & 31)))) {
        if (block++ == last) {
            return;
        }
    }

    for (i = 0; i < sNumTextures; i++) {
        if (sTextures[i].used == 1 && sTextures[i].addr < start + size &&
            sTextures[i].addr + sTextures[i].bytes > start) {
            retire_texture(&sTextures[i]);
        }
    }
}

static int alloc_texture_memory(struct Texture* tex, u32 size) {
    int class = 6, pages = 1, i, j, best = -1;
    u32 bestFrame = 0xFFFFFFFF;

    while ((1u << class) < size) {
        class++;
    }
    if (size >= sFailedSize) {
        return 0;
    }
    if (class > 14) {
        pages = 1 << (class - 14);
    }

    if (pages == 1) {
        int slots = TEX_PAGE_SIZE >> class;

        // A free slot in a page with the same size
        for (i = 0; i < TEX_PAGES; i++) {
            if (sPages[i].class != class || sPages[i].taken || sPages[i].count == slots) {
                continue;
            }
            for (j = 0; j < slots; j++) {
                if (!(sPages[i].slots[j >> 5] & (1u << (j & 31)))) {
                    take_slot(tex, i, j);
                    return 1;
                }
            }
        }
    }

    // Free pages, or the ones that weren't used for the longest time
    for (i = 0; i + pages <= TEX_PAGES; i++) {
        u32 last = 0;
        for (j = i; j < i + pages; j++) {
            if (sPages[j].class != 0 && (sPages[j].count != 0 || sPages[j].taken)) {
                u32 frame = sPages[j].lastFrame + 1;
                last = (frame > last) ? frame : last;
            }
        }
        if (last < bestFrame && (last == 0 || !in_use(last - 1))) {
            best = i;
            bestFrame = last;
        }
    }

    // A single old slot can be better than a whole page
    if (pages == 1 && (best < 0 || bestFrame != 0)) {
        struct Texture* oldest = NULL;
        int freed = 0;
        for (j = 0; j < sNumTextures; j++) {
            struct Texture* other = &sTextures[j];
            if (other->used == 1 && sPages[other->page].class == class && !in_use(other->lastFrame) &&
                (oldest == NULL || other->lastFrame < oldest->lastFrame)) {
                // Free everything that is old enough, so that this isn't needed for each texture
                if (other->lastFrame + 30 < sFrame && sPages[other->page].count > 1) {
                    remove_texture(other);
                    freed = 1;
                } else {
                    oldest = other;
                }
            }
        }
        if (freed) {
            return alloc_texture_memory(tex, size);
        }
        if (oldest != NULL && (best < 0 || oldest->lastFrame + 30 < sFrame)) {
            u32 vram = oldest->vram;
            i = oldest->page;
            remove_texture(oldest);
            take_slot(tex, i, ((vram << 3) - i * TEX_PAGE_SIZE) >> class);
            return 1;
        }
    }
    if (best < 0) {
        sFailedSize = size;
        return 0;
    }

    // Free everything in there, including textures that only partly overlap
    for (i = best; i < best + pages; i++) {
        int first = i, count, k;
        while (sPages[first].taken) {
            first--;
        }
        if (sPages[first].class == 0) {
            continue;
        }
        count = sPages[first].pages;
        for (j = 0; j < sNumTextures; j++) {
            if (sTextures[j].used == 1 && sTextures[j].page == first) {
                remove_texture(&sTextures[j]);
            }
        }
        for (k = first; k < first + count; k++) {
            sPages[k].class = 0;
            sPages[k].taken = 0;
        }
    }
    for (i = best; i < best + pages; i++) {
        sPages[i].class = class;
        sPages[i].taken = i != best;
        sPages[i].pages = pages;
        sPages[i].count = 0;
        sPages[i].lastFrame = sFrame;
        memset(sPages[i].slots, 0, sizeof(sPages[i].slots));
    }
    take_slot(tex, best, 0);
    return 1;
}

static void touch_texture(struct Texture* tex) {
    int i;
    tex->lastFrame = sFrame;
    for (i = tex->page; i < tex->page + sPages[tex->page].pages; i++) {
        sPages[i].lastFrame = sFrame;
    }
}

/**
 * Returns the position of a palette in VRAM, in units of 16 bytes.
 */
static u32 upload_palette(const u16* colors, int count) {
    struct Palette* first = (count > 32) ? sPalettes : sPalettes + LARGE_PALETTES;
    int slots = (count > 32) ? LARGE_PALETTES : SMALL_PALETTES;
    struct Palette* best = NULL;
    u32 hash1 = count, hash2 = 0x811C9DC5, addr;
    int i;

    for (i = 0; i < count; i++) {
        hash1 = hash1 * 33 + colors[i];
        hash2 = (hash2 ^ colors[i]) * 0x01000193;
    }
    // Start where it's likely to be found
    for (i = 0; i < slots; i++) {
        struct Palette* pal = &first[(hash2 + i) & (slots - 1)];
        if (pal->hash1 == hash1 && pal->hash2 == hash2) {
            best = pal;
            break;
        }
        if (!in_use(pal->lastFrame) && (best == NULL || pal->lastFrame < best->lastFrame)) {
            best = pal;
        }
    }
    if (best == NULL) {
        best = first;
    }
    addr = (best >= sPalettes + LARGE_PALETTES) ? 0x10000 + (best - sPalettes - LARGE_PALETTES) * 64
                                                : (best - sPalettes) * 512;
    if (best->hash1 != hash1 || best->hash2 != hash2) {
        best->hash1 = hash1;
        best->hash2 = hash2;
        memcpy(queue_upload(0x06880000 + addr, count * 2), colors, count * 2);
    }
    best->lastFrame = sFrame;
    return addr >> 4;
}

/**
 * Palettes are often the same as before, so remember where the result is for what they're made of.
 */
struct PaletteKey {
    const u16* colors[2]; // for color indexed textures, or the format otherwise
    u32 frame;            // colors in RAM are only checked once per frame
    s16 base[3], slope[3];
    u8 usesAlpha, bake;
    u16 size;
};

static struct {
    struct PaletteKey key;
    u32 hash1, hash2; // of the palette that was uploaded
    u32 addr;         // as used by the hardware
    u32 key3;
    s16 swapIndex;
    s16 isTransparent;
} sPaletteCache[128];

static u32 hash_words(const void* data, int words) {
    const u32* w = data;
    u32 hash = 0;

    while (words-- > 0) {
        hash = (hash ^ *w++) * 0x01000193;
        hash ^= hash >> 15;
    }
    return hash;
}

static inline int equal_words(const void* a, const void* b, int words) {
    const u32 *x = a, *y = b;

    while (words-- > 0) {
        if (*x++ != *y++) {
            return 0;
        }
    }
    return 1;
}

static struct Palette* palette_at(u32 addr) {
    return (addr >= 0x1000) ? &sPalettes[LARGE_PALETTES + ((addr - 0x1000) >> 2)] : &sPalettes[addr >> 5];
}

static inline u16 rgba16(u16 c) {
    return (c >> 11) | (((c >> 6) & 31) << 5) | (((c >> 1) & 31) << 10) | (c << 15);
}

static u32 sample_texture(const u8* addr, u32 size) {
    const u32* data = (const u32*) ((u32) addr & ~3);
    u32 step = (size / 4) / 13, sum = 0;
    int i;

    if (step == 0) {
        step = 1;
    }
    for (i = 0; i < 13 && i * step * 4 < size; i++) {
        sum = (sum << 5) - sum + data[i * step];
    }
    return sum;
}

/*
 * Combiner
 */

struct Corner {
    int texel, shade;
};

static int color_input(int source, int channel, struct Corner in, int combined, int isC) {
    int shift = 24 - channel * 8;

    switch (source) {
        case 0:
            return combined;
        case 1:
        case 2:
            return in.texel;
        case 3:
            return (sPrimColor >> shift) & 0xFF;
        case 4:
            return in.shade;
        case 5:
            return (sEnvColor >> shift) & 0xFF;
        case 6:
            return isC ? 0 : 255;
        case 8:
        case 9:
        case 11:
            return isC ? 255 : 0;
        case 10:
            return isC ? sPrimColor & 0xFF : 0;
        case 12:
            return isC ? sEnvColor & 0xFF : 0;
    }
    return 0;
}

static int eval_color(int channel, struct Corner in) {
    u32 w0 = sCombine0, w1 = sCombine1;
    int a = color_input((w0 >> 20) & 15, channel, in, 0, 0);
    int b = color_input((w1 >> 28) & 15, channel, in, 0, 0);
    int c = color_input((w0 >> 15) & 31, channel, in, 0, 1);
    int d = color_input((w1 >> 15) & 7, channel, in, 0, 0);
    int result = (a - b) * c / 255 + d;

    if ((sOtherModeH & (3 << 20)) == (1 << 20)) {
        a = color_input((w0 >> 5) & 15, channel, in, result, 0);
        b = color_input((w1 >> 24) & 15, channel, in, result, 0);
        c = color_input(w0 & 31, channel, in, result, 1);
        d = color_input((w1 >> 6) & 7, channel, in, result, 0);
        result = (a - b) * c / 255 + d;
    }
    return result;
}

static int alpha_input(int source, struct Corner in, int combined, int isC) {
    switch (source) {
        case 0:
            return isC ? 255 : combined;
        case 1:
        case 2:
            return in.texel;
        case 3:
            return sPrimColor & 0xFF;
        case 4:
            return in.shade;
        case 5:
            return sEnvColor & 0xFF;
        case 6:
            return isC ? 0 : 255;
    }
    return 0;
}

static int eval_alpha(struct Corner in) {
    u32 w0 = sCombine0, w1 = sCombine1;
    int a = alpha_input((w0 >> 12) & 7, in, 0, 0);
    int b = alpha_input((w1 >> 12) & 7, in, 0, 0);
    int c = alpha_input((w0 >> 9) & 7, in, 0, 1);
    int d = alpha_input((w1 >> 9) & 7, in, 0, 0);
    int result = (a - b) * c / 255 + d;

    if ((sOtherModeH & (3 << 20)) == (1 << 20)) {
        a = alpha_input((w1 >> 21) & 7, in, result, 0);
        b = alpha_input((w1 >> 3) & 7, in, result, 0);
        c = alpha_input((w1 >> 18) & 7, in, result, 1);
        d = alpha_input(w1 & 7, in, result, 0);
        result = (a - b) * c / 255 + d;
    }
    return (result < 0) ? 0 : (result > 255) ? 255 : result;
}

static inline int clamp255(int v) {
    return (v < 0) ? 0 : (v > 255) ? 255 : v;
}

static inline u16 rgb15(int r, int g, int b) {
    return (clamp255(r) >> 3) | ((clamp255(g) >> 3) << 5) | ((clamp255(b) >> 3) << 10);
}

/*
 * Textures
 */

static int log2_size(int size) {
    int log = 3;
    while ((8 << (log - 3)) < size && log < 10) {
        log++;
    }
    return log;
}

static int texture_axis(int cm, int mask, int lo, int hi, int* size) {
    int tileSize = (((hi - lo) & 0xFFF) >> 2) + 1;

    if (mask == 0) {
        *size = tileSize;
        return 0;
    }
    *size = 1 << mask;
    if ((cm & G_TX_CLAMP) && tileSize <= *size) {
        *size = tileSize;
        return 0;
    }
    return (cm & G_TX_MIRROR) ? 2 : 1;
}

static const struct Load* find_load(const struct Tile* tile) {
    int i;

    if (tile == &sImageTile) {
        return &sImageLoad;
    }
    for (i = 0; i < 8; i++) {
        const struct Load* load = &sLoads[(sNextLoad - 1 - i) & 7];
        if (load->addr != NULL && load->tmem == tile->tmem) {
            return load;
        }
    }
    return NULL;
}

// What setup_texture() found, for the material cache
static struct {
    struct Texture* texture;
    struct Palette* palette;
    int failed;
} sFound;

/**
 * Find or convert the texture of a tile. The size that the texture gets from padding only matters
 * outside of the area that is drawn.
 */
static int setup_texture(const struct Tile* tile, const s16 base[3], const s16 texelSlope[3], int usesAlpha, int bake) {
    const struct Load* load = find_load(tile);
    const u8* addr;
    struct Texture* tex;
    int width, height, wrapS, wrapT, logW, logH, stride, bpp, i, x, y;
    int format, isTransparent = 0, bits;
    u32 key1, key2, key3 = 0, hash, sample = 0, srcSize;
    u16 palette[256];
    int paletteSize = 0, swapIndex = -1;
    u8 transparent[256];
    struct PaletteKey paletteKey;
    int cache = 0, paletteReady = 0;

    if (load == NULL) {
        return 0;
    }

    addr = load->addr;
    bpp = 4 << tile->siz;
    wrapS = texture_axis(tile->cms, tile->maskS, tile->uls, tile->lrs, &width);
    wrapT = texture_axis(tile->cmt, tile->maskT, tile->ult, tile->lrt, &height);
    if (width > 1024 || height > 1024) {
        return 0;
    }
    logW = log2_size(width);
    logH = log2_size(height);
    stride = load->stride ? load->stride : tile->line * ((tile->siz == G_IM_SIZ_32b) ? 16 : 8);
    if (stride == 0) {
        stride = (width * bpp) >> 3;
    }
    srcSize = stride * (height - 1) + ((width * bpp + 7) >> 3);

    // Palettes are handled before the lookup, as they often change
    if (tile->fmt == G_IM_FMT_CI) {
        paletteSize = (tile->siz == G_IM_SIZ_4b) ? 16 : 256;
        format = (paletteSize == 16) ? GX_TEX_PAL16 : GX_TEX_PAL256;
        bits = (paletteSize == 16) ? 4 : 8;
        paletteKey.colors[0] = sTlut[(paletteSize == 16) ? tile->palette & 15 : 0];
        paletteKey.colors[1] = (paletteSize == 16) ? NULL : sTlut[15];
        paletteKey.frame = sFrame;
    } else if (tile->fmt == G_IM_FMT_IA || tile->fmt == G_IM_FMT_I) {
        format = GX_TEX_A3I5;
        if (usesAlpha && (tile->fmt == G_IM_FMT_I || tile->siz == G_IM_SIZ_16b)) {
            format = GX_TEX_A5I3;
        }
        paletteSize = (format == GX_TEX_A3I5) ? 32 : 8;
        bits = 8;
        paletteKey.colors[0] = paletteKey.colors[1] = NULL;
        paletteKey.frame = 0;
    } else {
        format = GX_TEX_RGB;
        bits = 16;
    }
    if (paletteSize != 0) {
        for (i = 0; i < 3; i++) {
            paletteKey.base[i] = bake ? base[i] : 0;
            paletteKey.slope[i] = bake ? texelSlope[i] : 0;
        }
        paletteKey.usesAlpha = usesAlpha;
        paletteKey.bake = bake;
        paletteKey.size = paletteSize;
        cache = hash_words(&paletteKey, sizeof(paletteKey) / 4) % 128;
        if (equal_words(&sPaletteCache[cache].key, &paletteKey, sizeof(paletteKey) / 4)) {
            struct Palette* pal = palette_at(sPaletteCache[cache].addr);
            if (pal->hash1 == sPaletteCache[cache].hash1 && pal->hash2 == sPaletteCache[cache].hash2) {
                pal->lastFrame = sFrame;
                paletteReady = 1;
                key3 = sPaletteCache[cache].key3;
                isTransparent = sPaletteCache[cache].isTransparent;
                swapIndex = sPaletteCache[cache].swapIndex;
            }
        }
    }
    if (paletteReady) {
        // This is only needed again if the texture has to be converted
    } else if (tile->fmt == G_IM_FMT_CI) {
        for (i = 0; i < paletteSize; i += 16) {
            const u16* colors = sTlut[(paletteSize == 16) ? tile->palette & 15 : i >> 4];
            for (x = 0; x < 16; x++) {
                u16 c = colors ? rgba16(colors[x]) : 0;
                transparent[i + x] = usesAlpha && !(c & 0x8000);
                isTransparent |= transparent[i + x];
                palette[i + x] = c & 0x7FFF;
            }
        }
        // Only color 0 can be transparent, so swap another transparent color with it
        if (isTransparent) {
            u32 bitmap = 0;
            if (!transparent[0]) {
                for (swapIndex = 0; !transparent[swapIndex]; swapIndex++) {}
                palette[swapIndex] = palette[0];
                bitmap = swapIndex + 1;
            }
            for (i = 1; i < paletteSize; i++) {
                bitmap = bitmap * 33 + transparent[i];
            }
            key3 = bitmap;
        }
        if (bake) {
            for (i = 0; i < paletteSize; i++) {
                int r = (palette[i] & 31) << 3, g = ((palette[i] >> 5) & 31) << 3, b = ((palette[i] >> 10) & 31) << 3;
                palette[i] = rgb15(base[0] + r * texelSlope[0] / 255, base[1] + g * texelSlope[1] / 255,
                                   base[2] + b * texelSlope[2] / 255);
            }
        }
    } else if (paletteSize != 0) {
        for (i = 0; i < paletteSize; i++) {
            int level = i * 255 / (paletteSize - 1);
            palette[i] = bake ? rgb15(base[0] + level * texelSlope[0] / 255, base[1] + level * texelSlope[1] / 255,
                                      base[2] + level * texelSlope[2] / 255)
                              : rgb15(level, level, level);
        }
    }

    key1 = (tile->fmt << 29) | (tile->siz << 27) | (usesAlpha << 26) | stride;
    key2 = (width << 16) | height;
    hash = ((u32) addr >> 5) % TEX_HASH;
    for (tex = sTextureHash[hash]; tex != NULL; tex = tex->next) {
        if (tex->addr == addr && tex->key1 == key1 && tex->key2 == key2 && tex->key3 == key3) {
            break;
        }
    }
    if (tex != NULL && tex->checkedFrame != sFrame) {
        // Some textures are drawn by the game, so they can change without being loaded
        tex->checkedFrame = sFrame;
        sample = sample_texture(addr, srcSize);
        if (sample != tex->sample) {
            retire_texture(tex);
            tex = NULL;
        }
    }

    if (tex == NULL) {
        u32 size = ((bits << logW) << logH) >> 3;
        if (isTransparent && paletteReady) {
            for (i = 0; i < paletteSize; i += 16) {
                const u16* colors = sTlut[(paletteSize == 16) ? tile->palette & 15 : i >> 4];
                for (x = 0; x < 16; x++) {
                    transparent[i + x] = colors == NULL || !(colors[x] & 1);
                }
            }
        }
        int fullW = 1 << logW, fullH = 1 << logH;
        u8* out;

        if (sFreeTextures == NULL) {
            struct Texture* oldest = NULL;
            for (i = 0; i < sNumTextures; i++) {
                if (sTextures[i].used == 1 && !in_use(sTextures[i].lastFrame) &&
                    (oldest == NULL || sTextures[i].lastFrame < oldest->lastFrame)) {
                    oldest = &sTextures[i];
                }
            }
            if (oldest == NULL) {
                return 0;
            }
            remove_texture(oldest);
        }
        tex = sFreeTextures;
        if (!alloc_texture_memory(tex, size)) {
            return 0;
        }
        // Other textures may have been freed by the allocation, but those are in front of this one
        {
            struct Texture** link = &sFreeTextures;
            while (*link != tex) {
                link = &(*link)->next;
            }
            *link = tex->next;
        }
        tex->used = 1;
        tex->serial = ++sTextureSerial;
        if (tex >= sTextures + sNumTextures) {
            sNumTextures = tex - sTextures + 1;
        }
        tex->addr = addr;
        for (i = ((u32) addr & 0xFFFFFF) >> 12; i <= (((u32) addr + srcSize - 1) & 0xFFFFFF) >> 12; i++) {
            sTextureBlocks[i >> 5] |= 1u << (i & 31);
        }
        tex->key1 = key1;
        tex->key2 = key2;
        tex->key3 = key3;
        tex->sample = sample_texture(addr, srcSize);
        tex->checkedFrame = sFrame;
        tex->bytes = srcSize;
        tex->next = sTextureHash[hash];
        sTextureHash[hash] = tex;

        out = queue_upload(0x06800000 + (tex->vram << 3), size);
        if (bpp == 16 && format == GX_TEX_RGB && width == fullW) {
            u32 opaque = usesAlpha ? 0 : 0x80008000;
            for (y = 0; y < height; y++) {
                const u16* row = (const u16*) (addr + stride * y);
                u32* dest = (u32*) out + y * (fullW >> 1);
                for (x = 0; x < fullW; x += 2) {
                    u32 c = row[x] | (row[x + 1] << 16);
                    *dest++ = ((c >> 11) & 0x001F001F) | ((c >> 1) & 0x03E003E0) | ((c << 9) & 0x7C007C00) |
                              ((c & 0x00010001) << 15) | opaque;
                }
            }
            fullH = 0;
        } else if (tile->fmt == G_IM_FMT_CI && width == fullW && (bpp == 4 || bpp == 8)) {
            // Colors only have to be exchanged because of transparency
            u8 swap[256];
            for (i = 0; i < 256; i++) {
                swap[i] = !isTransparent || i >= paletteSize ? i : transparent[i] ? 0 : (i == 0) ? swapIndex : i;
            }
            for (y = 0; y < height; y++) {
                const u8* row = addr + stride * y;
                u32* dest = (u32*) (out + ((bits * y << logW) >> 3));
                if (bpp == 8) {
                    for (x = 0; x < fullW; x += 4, row += 4) {
                        *dest++ = swap[row[0]] | (swap[row[1]] << 8) | (swap[row[2]] << 16) | (swap[row[3]] << 24);
                    }
                } else {
                    for (x = 0; x < fullW; x += 8, row += 4) {
                        u32 a = row[0], b = row[1], c = row[2], d = row[3];
                        *dest++ = swap[a >> 4] | (swap[a & 15] << 4) | (swap[b >> 4] << 8) | (swap[b & 15] << 12) |
                                  (swap[c >> 4] << 16) | (swap[c & 15] << 20) | (swap[d >> 4] << 24) |
                                  (swap[d & 15] << 28);
                    }
                }
            }
            fullH = 0;
        }
        for (y = 0; y < fullH; y++) {
            const u8* row = addr + stride * ((y < height) ? y : height - 1);

            for (x = 0; x < fullW; x++) {
                int sx = (x < width) ? x : width - 1;
                int value, intensity, alpha;

                switch (bpp) {
                    case 4:
                        value = (sx & 1) ? row[sx >> 1] & 15 : row[sx >> 1] >> 4;
                        break;
                    case 8:
                        value = row[sx];
                        break;
                    case 16:
                        value = ((const u16*) row)[sx];
                        break;
                    default: // bytes in memory are r, g, b, a
                        value = ((row[sx * 4] >> 3) << 11) | ((row[sx * 4 + 1] >> 3) << 6) |
                                ((row[sx * 4 + 2] >> 3) << 1) | (row[sx * 4 + 3] >> 7);
                        break;
                }

                if (format == GX_TEX_RGB) {
                    ((u16*) out)[x] = rgba16(value) | (usesAlpha ? 0 : 0x8000);
                } else if (tile->fmt == G_IM_FMT_CI) {
                    if (isTransparent) {
                        value = transparent[value] ? 0 : (value == 0) ? swapIndex : value;
                    }
                    if (format == GX_TEX_PAL256) {
                        out[x] = value;
                    } else if (x & 1) {
                        out[x >> 1] |= value << 4;
                    } else {
                        out[x >> 1] = value;
                    }
                } else {
                    if (tile->fmt == G_IM_FMT_I) {
                        intensity = alpha = (bpp == 4) ? value * 17 : value;
                    } else if (bpp == 4) {
                        intensity = (value >> 1) * 255 / 7;
                        alpha = (value & 1) ? 255 : 0;
                    } else if (bpp == 8) {
                        intensity = (value >> 4) * 17;
                        alpha = (value & 15) * 17;
                    } else {
                        intensity = value >> 8;
                        alpha = value & 0xFF;
                    }
                    if (!usesAlpha) {
                        alpha = 255;
                    }
                    out[x] = (format == GX_TEX_A3I5) ? (intensity >> 3) | ((alpha >> 5) << 5)
                                                     : (intensity >> 5) | ((alpha >> 3) << 3);
                }
            }
            out += (bits << logW) >> 3;
        }
    }

    if (tex->lastFrame != sFrame) {
        touch_texture(tex);
    }

    if (paletteSize == 0) {
        sMat.palette = 0;
    } else {
        if (!paletteReady) {
            u32 where = upload_palette(palette, paletteSize);
            sPaletteCache[cache].key = paletteKey;
            sPaletteCache[cache].addr = where;
            sPaletteCache[cache].hash1 = palette_at(where)->hash1;
            sPaletteCache[cache].hash2 = palette_at(where)->hash2;
            sPaletteCache[cache].key3 = key3;
            sPaletteCache[cache].isTransparent = isTransparent;
            sPaletteCache[cache].swapIndex = swapIndex;
        }
        sMat.palette = sPaletteCache[cache].addr;
        sFound.palette = palette_at(sMat.palette);
    }
    sFound.texture = tex;
    sMat.teximage = tex->vram | ((logW - 3) << 20) | ((logH - 3) << 23) | (format << 26);
    if (isTransparent) {
        sMat.teximage |= 1 << 29;
    }
    if (wrapS) {
        sMat.teximage |= (wrapS == 2) ? (5 << 16) : (1 << 16);
    }
    if (wrapT) {
        sMat.teximage |= (wrapT == 2) ? (5 << 17) : (1 << 17);
    }
    return 1;
}

static void set_axis_scale(int shift, int scale, int tileStart, s32* outScale, s32* outOffset) {
    s32 result = scale;
    if (shift > 10) {
        result <<= 16 - shift;
    } else {
        result >>= shift;
    }
    *outScale = result >> 1; // S10.5 to 12.4
    *outOffset = -(tileStart << 2);
}

/*
 * The result of the combiner for all corners, which only depends on a few words of state
 */
struct CombinerResult {
    u32 key[5];
    s16 base[3], texel[3], shade[3], both[3];
    s16 alpha[4];
    u8 usesTexel, usesShade, pureTexel;
};

static struct CombinerResult sCombinerCache[64];

static ITCM const struct CombinerResult* eval_combiner(void) {
    static const struct Corner corners[4] = { { 0, 0 }, { 255, 0 }, { 0, 255 }, { 255, 255 } };
    u32 key[5] = { sCombine0, sCombine1, sPrimColor, sEnvColor, (sOtherModeH & (3 << 20)) | 1 };
    struct CombinerResult* result = &sCombinerCache[hash_words(key, 5) % 64];
    int i;

    if (equal_words(result->key, key, 5)) {
        return result;
    }
    memcpy(result->key, key, sizeof(key));
    result->usesTexel = result->usesShade = 0;
    result->pureTexel = 1;
    for (i = 0; i < 3; i++) {
        int c0 = eval_color(i, corners[0]), cT = eval_color(i, corners[1]);
        int cS = eval_color(i, corners[2]), cTS = eval_color(i, corners[3]);
        result->base[i] = c0;
        result->texel[i] = cT - c0;
        result->shade[i] = cS - c0;
        result->both[i] = cTS - cT - cS + c0;
        result->usesTexel |= result->texel[i] != 0 || result->both[i] != 0;
        result->usesShade |= result->shade[i] != 0 || result->both[i] != 0;
        result->pureTexel &= result->base[i] == 0 && result->shade[i] == 0;
    }
    for (i = 0; i < 4; i++) {
        result->alpha[i] = eval_alpha(corners[i]);
    }
    return result;
}

/**
 * Translate the combiner, texture and render mode.
 */
static void translate_material(int isRect, const struct Tile* t) {
    s16 base[3], texel[3], shade[3], both[3];
    int cycle = (sOtherModeH >> 20) & 3;
    int hasTexture = (sTextureOn || isRect == 2) && isRect != 1;
    int usesTexel = 0, usesShade = 0, pureTexel = 1, bake = 0;
    int alpha[4], i, translucent, texEdge, usesAlpha;
    int useTexture;
    u32 attr = 0;

    if (cycle >= 2) {
        for (i = 0; i < 3; i++) {
            base[i] = shade[i] = both[i] = 0;
            texel[i] = 255;
        }
        usesTexel = 1;
        alpha[0] = alpha[2] = 0;
        alpha[1] = alpha[3] = 255;
        translucent = 0;
        texEdge = 1;
    } else {
        const struct CombinerResult* result = eval_combiner();
        for (i = 0; i < 3; i++) {
            base[i] = result->base[i];
            texel[i] = result->texel[i];
            shade[i] = result->shade[i];
            both[i] = result->both[i];
        }
        for (i = 0; i < 4; i++) {
            alpha[i] = result->alpha[i];
        }
        usesTexel = result->usesTexel;
        usesShade = result->usesShade;
        pureTexel = result->pureTexel;
        translucent = (sOtherModeL & FORCE_BL) && ((sOtherModeL >> 18) & 3) == 0 && !(sOtherModeL & CVG_X_ALPHA);
        if (cycle == 1) {
            translucent = (sOtherModeL & FORCE_BL) && ((sOtherModeL >> 16) & 3) == 0 && !(sOtherModeL & CVG_X_ALPHA);
        }
        texEdge = (sOtherModeL & CVG_X_ALPHA) || (sOtherModeL & 3) == G_AC_THRESHOLD;
    }

    useTexture = hasTexture && (usesTexel || ((translucent || texEdge) && alpha[0] != alpha[1]) ||
                                ((translucent || texEdge) && alpha[2] != alpha[3]));
    usesAlpha = (translucent || texEdge) && (alpha[0] != alpha[1] || alpha[2] != alpha[3]);

    sMat.textured = 0;
    sMat.teximage = 0;
    sMat.palette = 0;
    if (useTexture) {
        if (!pureTexel && !usesShade) {
            bake = t->fmt != G_IM_FMT_RGBA;
        }
        // Colors that don't depend on the texel still need its alpha
        if (!usesTexel && t->fmt != G_IM_FMT_RGBA) {
            s16 white[3] = { 255, 255, 255 }, none[3] = { 0, 0, 0 };
            sMat.textured = setup_texture(t, white, none, usesAlpha, 1);
        } else {
            sMat.textured = setup_texture(t, base, texel, usesAlpha, bake);
        }
        sFound.failed = !sMat.textured;
        set_axis_scale(t->shiftS, (isRect == 2) ? 0x10000 : sTextureScaleS, t->uls, &sMat.scaleS, &sMat.offsetS);
        set_axis_scale(t->shiftT, (isRect == 2) ? 0x10000 : sTextureScaleT, t->ult, &sMat.scaleT, &sMat.offsetT);
        if (((sOtherModeH >> 12) & 3) != 0 && isRect != 2) {
            // Bilinear filtering samples half a texel earlier
            sMat.offsetS += 8;
            sMat.offsetT += 8;
        }
    }

    sMat.plainShade = 1;
    for (i = 0; i < 3; i++) {
        if (bake && sMat.textured) {
            sMat.base[i] = 255;
            sMat.slope[i] = 0;
        } else {
            sMat.base[i] = base[i] + texel[i];
            sMat.slope[i] = shade[i] + both[i];
        }
        sMat.plainShade &= sMat.base[i] == 0 && sMat.slope[i] == 255;
    }
    sMat.useShade = usesShade;
    sMat.uniformColor = rgb15(sMat.base[0], sMat.base[1], sMat.base[2]);

    sMat.alphaFromShade = translucent && alpha[1] != alpha[3];
    sMat.alpha0 = translucent ? alpha[1] : 255;
    sMat.alpha1 = translucent ? alpha[3] : 255;
    sMat.hidden = 0;
    if (texEdge && !translucent && !sMat.textured && alpha[1] < 128 && alpha[3] < 128 && cycle < 2) {
        sMat.hidden = 1;
    }

    if (isRect) {
        attr = 0xC0;
    } else {
        if (!(sGeometryMode & G_CULL_FRONT)) {
            attr |= 0x80;
        }
        if (!(sGeometryMode & G_CULL_BACK)) {
            attr |= 0x40;
        }
        if (attr == 0) {
            sMat.hidden = 1;
        }
    }
    if (!isRect && (sGeometryMode & G_FOG)) {
        attr |= 1 << 15;
    }
    sMat.needsId = translucent || usesAlpha;
    attr |= 1 << 12; // draw dots that are smaller than a pixel
    sMat.polyAttr = attr;
    sMat.lastAlpha = -1;
}

/*
 * Most materials are the same in each frame, so remember the result of all of the above
 */
struct MaterialKey {
    u32 combine0, combine1, primColor, envColor, otherModeH, otherModeL;
    u32 geometry;
    u32 scaleS, scaleT;
    u32 tile[4], tileSize[2];
    const u8* addr;
    const u16* colors;
    u32 stride;
};

#define MATERIAL_WORDS (sizeof(struct MaterialKey) / 4)
#define MAX_MATERIALS 256

static struct Material {
    struct MaterialKey key;
    __typeof__(sMat) result;
    struct Texture* texture;
    struct Palette* palette;
    u32 serial, hash1, hash2;
    u32 colorSum, colorFrame;
} sMaterials[MAX_MATERIALS];
static u32 sMaterialHashes[MAX_MATERIALS]; // sets of 4
static u8 sMaterialNext[MAX_MATERIALS / 4];

static inline int palette_words(const struct Tile* t) {
    return (t->siz == G_IM_SIZ_4b) ? 8 : 128;
}

static ITCM int is_material_valid(struct Material* m, const struct Tile* t) {
    struct Texture* tex = m->texture;

    if (tex != NULL) {
        if (tex->serial != m->serial || tex->used != 1) {
            return 0;
        }
        if (tex->checkedFrame != sFrame) {
            if (sample_texture(tex->addr, tex->bytes) != tex->sample) {
                return 0;
            }
            tex->checkedFrame = sFrame;
        }
        if (m->palette != NULL) {
            if (m->palette->hash1 != m->hash1 || m->palette->hash2 != m->hash2) {
                return 0;
            }
            if (m->key.colors != NULL && m->colorFrame != sFrame) {
                if (hash_words(m->key.colors, palette_words(t)) != m->colorSum) {
                    return 0;
                }
                m->colorFrame = sFrame;
            }
            m->palette->lastFrame = sFrame;
        }
        if (tex->lastFrame != sFrame) {
            touch_texture(tex);
        }
    }
    return 1;
}

static ITCM void update_material(int isRect, const struct Tile* t) {
    struct MaterialKey key;
    struct Material* m;
    const struct Load* load = NULL;
    int hasTexture = (sTextureOn || isRect == 2) && isRect != 1;
    int canCache = 1;

    key.combine0 = sCombine0;
    key.combine1 = sCombine1;
    key.primColor = sPrimColor;
    key.envColor = sEnvColor;
    key.otherModeH = sOtherModeH;
    key.otherModeL = sOtherModeL;
    key.geometry = (sGeometryMode & (G_CULL_BOTH | G_FOG)) | (isRect << 1) | hasTexture;
    key.scaleS = sTextureScaleS;
    key.scaleT = sTextureScaleT;
    key.tile[0] = t->fmt | (t->siz << 8) | (t->palette << 16) | (t->shiftS << 24);
    key.tile[1] = t->shiftT | (t->maskS << 8) | (t->maskT << 16) | (t->cms << 24);
    key.tile[2] = t->cmt | (t->line << 16);
    key.tile[3] = 0;
    key.tileSize[0] = t->uls | (t->ult << 16);
    key.tileSize[1] = t->lrs | (t->lrt << 16);
    key.addr = NULL;
    key.colors = NULL;
    key.stride = 0;
    if (hasTexture && (load = find_load(t)) != NULL) {
        key.addr = load->addr;
        key.stride = load->stride;
        if (t->fmt == G_IM_FMT_CI) {
            int i, count = palette_words(t) / 8;
            key.colors = sTlut[(count == 1) ? t->palette & 15 : 0];
            canCache = key.colors != NULL && ((u32) key.colors & 3) == 0;
            // The colors have to be in one piece
            for (i = 1; i < count && canCache; i++) {
                canCache = sTlut[i] == key.colors + i * 16;
            }
        }
    } else {
        canCache = !hasTexture;
    }

    if (canCache) {
        u32 hash = hash_words(&key, MATERIAL_WORDS), set = (hash >> 4) % (MAX_MATERIALS / 4) * 4;
        int way, found = 0;

        for (way = 0; way < 4 && !found; way++) {
            if (sMaterialHashes[set + way] == hash) {
                m = &sMaterials[set + way];
                found = equal_words(&m->key, &key, MATERIAL_WORDS);
            }
        }
        if (!found) {
            way = set + (sMaterialNext[set / 4]++ & 3);
            m = &sMaterials[way];
            sMaterialHashes[way] = hash;
        }
        if (found && is_material_valid(m, t)) {
            sMat = m->result;
        } else {
            sFound.texture = NULL;
            sFound.palette = NULL;
            sFound.failed = 0;
            translate_material(isRect, t);
            m->key = key;
            m->result = sMat;
            m->texture = sFound.texture;
            m->palette = sFound.palette;
            if (sFound.texture != NULL) {
                m->serial = sFound.texture->serial;
            }
            if (sFound.palette != NULL) {
                m->hash1 = sFound.palette->hash1;
                m->hash2 = sFound.palette->hash2;
            }
            if (key.colors != NULL) {
                m->colorSum = hash_words(key.colors, palette_words(t));
                m->colorFrame = sFrame;
            }
            // Try again if there was no space for the texture
            if (sFound.failed) {
                m->key.combine0 = 0xFFFFFFFF;
                m->key.combine1 = 0xFFFFFFFF;
            }
        }
    } else {
        translate_material(isRect, t);
    }

    if (sMat.needsId) {
        // Polygons with the same ID don't blend with each other
        sPolyId = (sPolyId % 62) + 1;
        sMat.polyAttr |= sPolyId << 24;
    }
}

/*
 * Transformation
 */

static ITCM void matrix_multiply(s32 out[4][4], const s32 a[4][4], const s32 b[4][4]) {
    s32 result[4][4];
    int i, j;

    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            result[i][j] = ((s64) a[i][0] * b[0][j] + (s64) a[i][1] * b[1][j] + (s64) a[i][2] * b[2][j] +
                            (s64) a[i][3] * b[3][j]) >> 16;
        }
    }
    memcpy(out, result, sizeof(result));
}

static void read_matrix(s32 out[4][4], const s32* in) {
    int i;
    for (i = 0; i < 8; i++) {
        u32 whole = in[i], frac = in[i + 8];
        out[i >> 1][(i & 1) * 2] = (whole & 0xFFFF0000) | (frac >> 16);
        out[i >> 1][(i & 1) * 2 + 1] = (whole << 16) | (frac & 0xFFFF);
    }
}

static void end_triangles(void) {
    sInTriangles = 0;
}

static int floor_div(int a, int b) {
    return (a >= 0) ? a / b : -((-a + b - 1) / b);
}

static int scale_edge(int v, int max) {
    v = floor_div(v * 4 + 2, 5);
    return (v < 0) ? 0 : (v > max) ? max : v;
}

/**
 * Load the hardware matrix. The viewport is always the part of the screen that may be drawn to, and
 * the matrix is adjusted so that the image doesn't move.
 */
static ITCM void load_matrix(const s32 vp[4]) {
    int x0 = scale_edge(sScissor.x0, 256), x1 = scale_edge(sScissor.x1, 256);
    int y0 = scale_edge(sScissor.y0, 192), y1 = scale_edge(sScissor.y1, 192);
    s32 scaleX, scaleY, offsetX, offsetY;
    int i;

    if (x1 <= x0 || y1 <= y0) {
        sMat.hidden = 1;
        sLoadedMode = 0;
        x0 = y0 = 0;
        x1 = 256;
        y1 = 192;
    }

    // In units of 1/8 of an N64 pixel, where the DS is 5/4 smaller
    {
        s32 halfW = (x1 - x0) * 5, centerX = (x1 + x0) * 5;
        s32 halfH = (y1 - y0) * 5, centerY = (y1 + y0) * 5;
        scaleX = ((vp[2] - vp[0]) * 4 << 16) / halfW;
        offsetX = ((((vp[2] + vp[0]) * 4 - centerX)) << 16) / halfW;
        scaleY = ((vp[3] - vp[1]) * 4 << 16) / halfH;
        offsetY = -((((vp[3] + vp[1]) * 4 - centerY)) << 16) / halfH;
    }

    GX_VIEWPORT = x0 | ((192 - y1) << 8) | ((x1 - 1) << 16) | ((191 - y0) << 24);
    GX_MTX_MODE = 0;
    for (i = 0; i < 4; i++) {
        s32 w = sHwMatrix[i][3];
        GX_MTX_LOAD = ((s64) sHwMatrix[i][0] * scaleX + (s64) w * offsetX) >> 16;
        GX_MTX_LOAD = ((s64) sHwMatrix[i][1] * scaleY + (s64) w * offsetY) >> 16;
        GX_MTX_LOAD = sHwMatrix[i][2];
        GX_MTX_LOAD = w;
    }
    GX_MTX_MODE = 2;
}

static void update_mvp(void) {
    if (sDirty & DIRTY_MATRIX) {
        matrix_multiply(sMvp, sModelview[sMatrixDepth], sProjection);
        sDirty &= ~DIRTY_MATRIX;
    }
}

static s32 next_layer(void) {
    if (!sDepthSeen) {
        sBackLayer -= 1 << 12;
        if (sBackLayer < (3000 << 12)) {
            sBackLayer = 3000 << 12;
        }
        return sBackLayer;
    }
    if (sFrontLayer > 1100) {
        sFrontLayer--;
    }
    return sFrontLayer;
}

static ITCM void update_transform(void) {
    s32 vp[4] = { sViewport.x0, sViewport.y0, sViewport.x1, sViewport.y1 };
    int usesDepth = (sGeometryMode & G_ZBUFFER) && (sOtherModeL & Z_CMP);
    s64 factor = SCENE_SCALE;
    u32 mode = 0;
    int i, j;

    // The matrix only depends on the material by its use of depth
    if (usesDepth && sProjection[2][3] != 0) {
        mode = ((sOtherModeL & ZMODE_DEC) == ZMODE_DEC) ? 2 : 1;
        if (mode == sLoadedMode && !(sDirty & (DIRTY_MATRIX | DIRTY_TRANSFORM))) {
            return;
        }
    }
    sLoadedMode = mode;

    update_mvp();
    if (usesDepth) {
        sDepthSeen = 1;
        if ((sOtherModeL & ZMODE_DEC) == ZMODE_DEC) {
            factor -= SCENE_SCALE / 200;
        }
        // An orthographic projection has a constant W
        if (sProjection[0][3] == 0 && sProjection[1][3] == 0 && sProjection[2][3] == 0) {
            factor = next_layer();
        }
    } else {
        s32 w = sMvp[3][3];
        s32 layer = next_layer();
        if (sProjection[2][3] == 0) {
            factor = layer;
        } else {
            w = (w < 0) ? -w : w;
            factor = (w < 0x10000) ? layer : ((s64) layer << 16) / w;
            factor = (factor < 1) ? 1 : factor;
        }
    }

    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            s64 value = (s64) sMvp[i][j] * factor;
            value = (i < 3) ? value >> 4 : value >> 16;
            if (value > 0x7FFFFFFF) {
                value = 0x7FFFFFFF;
            } else if (value < -0x7FFFFFFF) {
                value = -0x7FFFFFFF;
            }
            sHwMatrix[i][j] = value;
        }
    }
    if (!usesDepth) {
        // Without depth nothing is clipped by it either, apart from what's behind the camera
        for (i = 0; i < 4; i++) {
            sHwMatrix[i][2] = 0;
        }
    }
    load_matrix(vp);
}

static void update_lights(void) {
    const s32(*m)[4] = sModelview[sMatrixDepth];
    int i, j;

    // Turn the lights to the space of the model
    for (i = 0; i < sNumLights; i++) {
        s32 dir[3];
        s64 length = 0;
        u32 root = 0, bit;
        u64 square;

        for (j = 0; j < 3; j++) {
            dir[j] = ((s64) m[j][0] * sLights[i].dir[0] + (s64) m[j][1] * sLights[i].dir[1] +
                      (s64) m[j][2] * sLights[i].dir[2]) >> 8;
            length += (s64) dir[j] * dir[j];
        }
        square = length;
        for (bit = 1u << 31; bit != 0; bit >>= 1) {
            if ((u64) (root | bit) * (root | bit) <= square) {
                root |= bit;
            }
        }
        if (root == 0) {
            root = 1;
        }
        for (j = 0; j < 3; j++) {
            sModelLights[i][j] = ((s64) dir[j] << 9) / root; // normals are up to 127
        }
    }
    sDirty &= ~DIRTY_LIGHTS;
}

/*
 * Drawing
 */

static ITCM u16 shade_color(int r, int g, int b) {
    if (sMat.plainShade) {
        return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10);
    }
    return rgb15(sMat.base[0] + (sMat.slope[0] * r >> 8), sMat.base[1] + (sMat.slope[1] * g >> 8),
                 sMat.base[2] + (sMat.slope[2] * b >> 8));
}

static ITCM void load_vertices(const Vtx* vtx, int first, int count) {
    int lighting = sGeometryMode & G_LIGHTING;
    int i, j;

    if (lighting && (sDirty & DIRTY_LIGHTS)) {
        update_lights();
    }
    for (i = first; i < first + count && i < 32; i++, vtx++) {
        struct CachedVertex* v = &sVertices[i];
        v->vtx = vtx;
        v->s = vtx->v.tc[0];
        v->t = vtx->v.tc[1];
        v->lit = 0;
        if (lighting) {
            int r = sLights[sNumLights].col[0], g = sLights[sNumLights].col[1], b = sLights[sNumLights].col[2];
            int nx = vtx->n.n[0], ny = vtx->n.n[1], nz = vtx->n.n[2];

            for (j = 0; j < sNumLights; j++) {
                int dot = nx * sModelLights[j][0] + ny * sModelLights[j][1] + nz * sModelLights[j][2];
                if (dot > 0) {
                    dot >>= 8;
                    r += (sLights[j].col[0] * dot) >> 8;
                    g += (sLights[j].col[1] * dot) >> 8;
                    b += (sLights[j].col[2] * dot) >> 8;
                }
            }
            v->lit = 1;
            v->color = rgb15(r, g, b);
            if (sGeometryMode & G_TEXTURE_GEN) {
                const s32(*m)[4] = sModelview[sMatrixDepth];
                s32 x = (s32) (((s64) nx * m[0][0] + (s64) ny * m[1][0] + (s64) nz * m[2][0]) >> 16);
                s32 y = (s32) (((s64) nx * m[0][1] + (s64) ny * m[1][1] + (s64) nz * m[2][1]) >> 16);
                v->s = (x + 128) << 7;
                v->t = (y + 128) << 7;
            }
        }
    }
}

static ITCM void draw_vertex(const struct CachedVertex* v) {
    const Vtx* vtx = v->vtx;
    const u32* pos = (const u32*) vtx;

    if (sMat.useShade) {
        if (v->lit) {
            if (sMat.plainShade) {
                GX_COLOR = v->color;
            } else {
                GX_COLOR = shade_color((v->color & 31) << 3, ((v->color >> 5) & 31) << 3, (v->color >> 10) << 3);
            }
        } else {
            GX_COLOR = shade_color(vtx->v.cn[0], vtx->v.cn[1], vtx->v.cn[2]);
        }
    }
    if (sMat.textured) {
        s32 s = ((v->s * sMat.scaleS) >> 16) + sMat.offsetS;
        s32 t = ((v->t * sMat.scaleT) >> 16) + sMat.offsetT;
        GX_TEXCOORD = (s & 0xFFFF) | (t << 16);
    }
    GX_VTX_16 = pos[0];
    GX_VTX_16 = (u16) vtx->v.ob[2];
}

static void begin_triangles(int alpha) {
    GX_POLY_ATTR = sMat.polyAttr | (alpha << 16);
    GX_TEXIMAGE = sMat.teximage;
    GX_TEXPLTT = sMat.palette;
    GX_BEGIN = 0;
    if (!sMat.useShade) {
        GX_COLOR = sMat.uniformColor;
    }
    sMat.lastAlpha = alpha;
    sInTriangles = 1;
}

static int poly_alpha(int shade) {
    int alpha = sMat.alpha0 + (sMat.alpha1 - sMat.alpha0) * shade / 255;
    return (alpha * 31 + 127) / 255;
}

static ITCM void draw_triangle(int a, int b, int c) {
    const struct CachedVertex *va = &sVertices[a & 31], *vb = &sVertices[b & 31], *vc = &sVertices[c & 31];
    int alpha;

    if (sDirty) {
        if (sDirty & DIRTY_MATERIAL) {
            update_material(0, &sTiles[sTextureTile]);
        }
        // The layer may change with the material
        if (sDirty & (DIRTY_MATRIX | DIRTY_TRANSFORM | DIRTY_MATERIAL)) {
            update_transform();
        }
        sDirty &= DIRTY_LIGHTS;
        sInTriangles = 0;
    }
    if (sMat.hidden || va->vtx == NULL || vb->vtx == NULL || vc->vtx == NULL) {
        return;
    }

    if (sMat.alphaFromShade) {
        alpha = poly_alpha((va->vtx->v.cn[3] + vb->vtx->v.cn[3] + vc->vtx->v.cn[3]) / 3);
    } else {
        alpha = sInTriangles ? sMat.lastAlpha : poly_alpha(255);
    }
    if (alpha == 0) { // this would be a wireframe
        return;
    }
    if (!sInTriangles || alpha != sMat.lastAlpha) {
        begin_triangles(alpha);
    }
    draw_vertex(va);
    draw_vertex(vb);
    draw_vertex(vc);
}

/**
 * Whether all vertices are outside of the same side of the view.
 */
static int is_culled(int first, int last) {
    int outside = 0x1F, i;

    update_mvp();
    for (i = first; i <= last && i < 32 && outside; i++) {
        const s16* p;
        s64 x, y, w;
        int flags = 0;

        if (sVertices[i].vtx == NULL) {
            return 0;
        }
        p = sVertices[i].vtx->v.ob;
        x = (s64) p[0] * sMvp[0][0] + (s64) p[1] * sMvp[1][0] + (s64) p[2] * sMvp[2][0] + sMvp[3][0];
        y = (s64) p[0] * sMvp[0][1] + (s64) p[1] * sMvp[1][1] + (s64) p[2] * sMvp[2][1] + sMvp[3][1];
        w = (s64) p[0] * sMvp[0][3] + (s64) p[1] * sMvp[1][3] + (s64) p[2] * sMvp[2][3] + sMvp[3][3];
        flags = (x > w) | ((x < -w) << 1) | ((y > w) << 2) | ((y < -w) << 3) | ((w <= 0) << 4);
        outside &= flags;
    }
    return outside != 0;
}

/**
 * Draw a rectangle in screen coordinates, with two fractional bits.
 */
static ITCM void draw_rect(int x0, int y0, int x1, int y1, int s0, int t0, int s1, int t1) {
    static const s32 screen[4] = { 0, 0, SCREEN_W, SCREEN_H };
    s32 layer = next_layer();
    int alpha = poly_alpha(255);

    sLoadedMode = 0;
    memset(sHwMatrix, 0, sizeof(sHwMatrix));
    sHwMatrix[0][0] = (s64) layer * 32 / 5;
    sHwMatrix[1][1] = -((s64) layer * 128 / 15);
    sHwMatrix[3][0] = -layer;
    sHwMatrix[3][1] = layer;
    sHwMatrix[3][3] = layer;
    load_matrix(screen);
    sDirty |= DIRTY_TRANSFORM | DIRTY_MATERIAL;

    if (alpha == 0 || sMat.hidden) {
        end_triangles();
        return;
    }
    sMat.useShade = 0;
    GX_POLY_ATTR = sMat.polyAttr | (alpha << 16);
    GX_TEXIMAGE = sMat.teximage;
    GX_TEXPLTT = sMat.palette;
    GX_BEGIN = 1;
    GX_COLOR = sMat.uniformColor;
    GX_TEXCOORD = (s0 & 0xFFFF) | (t0 << 16);
    GX_VTX_16 = (x0 & 0xFFFF) | (y0 << 16);
    GX_VTX_16 = 0;
    GX_TEXCOORD = (s0 & 0xFFFF) | (t1 << 16);
    GX_VTX_16 = (x0 & 0xFFFF) | (y1 << 16);
    GX_VTX_16 = 0;
    GX_TEXCOORD = (s1 & 0xFFFF) | (t1 << 16);
    GX_VTX_16 = (x1 & 0xFFFF) | (y1 << 16);
    GX_VTX_16 = 0;
    GX_TEXCOORD = (s1 & 0xFFFF) | (t0 << 16);
    GX_VTX_16 = (x1 & 0xFFFF) | (y0 << 16);
    GX_VTX_16 = 0;
    end_triangles();
}

static void fill_rect(u32 w0, u32 w1) {
    int x1 = (w0 >> 12) & 0xFFF, y1 = w0 & 0xFFF, x0 = (w1 >> 12) & 0xFFF, y0 = w1 & 0xFFF;
    int cycle = (sOtherModeH >> 20) & 3;

    if (sColorImage == sDepthImage && sDepthImage != 0) {
        // There's no need to clear depth, but what follows starts a new image
        sDepthSeen = 0;
        return;
    }
    if (cycle >= 2) {
        u16 color = sFillColor;
        x1 += 4;
        y1 += 4;
        memset(&sMat, 0, sizeof(sMat));
        sMat.uniformColor = rgba16(color) & 0x7FFF;
        sMat.alpha0 = sMat.alpha1 = 255;
        sMat.polyAttr = 0xC0;
    } else {
        update_material(1, sTiles);
    }
    draw_rect(x0, y0, x1, y1, 0, 0, 0, 0);
}

/**
 * Draw an image that is made of many rectangles, as textures of a size that the DS supports.
 */
static ITCM void flush_image(void) {
    const struct Tile* source = &sTiles[sImageRect.tile];
    int x, y;

    if (!sImageRect.active) {
        return;
    }
    sImageRect.active = 0;
    sImageTile = *source;
    sImageTile.uls = sImageTile.ult = 0;
    sImageTile.maskS = sImageTile.maskT = 0;
    sImageLoad.stride = sImageRect.stride;
    for (y = 0; y < sImageRect.height; y += 64) {
        int height = (sImageRect.height - y < 64) ? sImageRect.height - y : 64;

        for (x = 0; x < sImageRect.width; x += 64) {
            int width = (sImageRect.width - x < 64) ? sImageRect.width - x : 64;
            int left = (sImageRect.x + x) * 4, top = (sImageRect.y + y) * 4;

            sImageLoad.addr = sImageRect.source + y * sImageRect.stride + x * 2;
            sImageTile.lrs = (width - 1) << 2;
            sImageTile.lrt = (height - 1) << 2;
            update_material(2, &sImageTile);
            if (sMat.textured) {
                draw_rect(left, top, left + width * 4, top + height * 4, 0, 0, width << 4, height << 4);
            }
        }
    }
    sDirty |= DIRTY_MATERIAL | DIRTY_TRANSFORM;
}

/**
 * Add a rectangle to the current image if possible. This only handles images without scaling.
 */
static int add_to_image(const struct Tile* tile, int x0, int y0, int x1, int y1, int s, int t, int ds, int dt) {
    const struct Load* load = &sLoads[(sNextLoad - 1) & 7];
    int width = (x1 - x0) >> 2, height = (y1 - y0) >> 2;
    int tileW = ((tile->lrs - tile->uls) >> 2) + 1, tileH = ((tile->lrt - tile->ult) >> 2) + 1;
    const u8* source;

    if (tile->siz != G_IM_SIZ_16b || load->stride == 0 || load->tmem != tile->tmem || ds != 0x400 || dt != 0x400 ||
        ((x0 | y0 | x1 | y1) & 3) || ((s | t) & 31) || width <= 0 || height <= 0) {
        return 0;
    }
    s = (s >> 5) - (tile->uls >> 2);
    t = (t >> 5) - (tile->ult >> 2);
    if (s < 0 || t < 0 || s + width > tileW + 1 || t + height > tileH + 1) {
        return 0;
    }
    x0 >>= 2;
    y0 >>= 2;
    source = load->addr + t * load->stride + s * 2;

    if (sImageRect.active && load->stride == sImageRect.stride && &sTiles[sImageRect.tile] == tile) {
        if (x0 == sImageRect.x && width == sImageRect.width && y0 == sImageRect.y + sImageRect.height &&
            source == sImageRect.source + sImageRect.height * sImageRect.stride) {
            sImageRect.height += height;
            return 1;
        }
        if (y0 == sImageRect.y && height == sImageRect.height && x0 == sImageRect.x + sImageRect.width &&
            source == sImageRect.source + sImageRect.width * 2) {
            sImageRect.width += width;
            return 1;
        }
    }
    flush_image();
    sImageRect.active = 1;
    sImageRect.tile = tile - sTiles;
    sImageRect.x = x0;
    sImageRect.y = y0;
    sImageRect.width = width;
    sImageRect.height = height;
    sImageRect.source = source;
    sImageRect.stride = load->stride;
    return 1;
}

static void texture_rect(u32 w0, u32 w1, u32 st, u32 delta, int flip) {
    int x1 = (w0 >> 12) & 0xFFF, y1 = w0 & 0xFFF, x0 = (w1 >> 12) & 0xFFF, y0 = w1 & 0xFFF;
    int s = (s16) (st >> 16), t = (s16) st, ds = (s16) (delta >> 16), dt = (s16) delta;
    int cycle = (sOtherModeH >> 20) & 3;
    int s1, t1;

    // Coordinates that are left of or above the screen are encoded as large numbers
    if (x0 > x1) {
        x0 -= 0x1000;
    }
    if (y0 > y1) {
        y0 -= 0x1000;
    }
    if (cycle >= 2) {
        // The last pixel is included in this mode, but the game often adds it to the size as well.
        // Images always have an even size.
        x1 += (x1 - x0) & 4;
        y1 += (y1 - y0) & 4;
        if (cycle == 2) {
            ds >>= 2;
        }
    }
    if (!flip && add_to_image(&sTiles[(w1 >> 24) & 7], x0, y0, x1, y1, s, t, ds, dt)) {
        return;
    }
    flush_image();
    update_material(2, &sTiles[(w1 >> 24) & 7]);
    if (!sMat.textured) {
        sDirty |= DIRTY_MATERIAL;
        return;
    }

    // Positions have 2 fractional bits, steps 10 and coordinates 5
    s1 = s + ((ds * (flip ? y1 - y0 : x1 - x0)) >> 7);
    t1 = t + ((dt * (flip ? x1 - x0 : y1 - y0)) >> 7);
    s = ((s * (sMat.scaleS >> 4)) >> 12) + sMat.offsetS;
    s1 = ((s1 * (sMat.scaleS >> 4)) >> 12) + sMat.offsetS;
    t = ((t * (sMat.scaleT >> 4)) >> 12) + sMat.offsetT;
    t1 = ((t1 * (sMat.scaleT >> 4)) >> 12) + sMat.offsetT;
    draw_rect(x0, y0, x1, y1, s, t, s1, t1);
}

/*
 * Commands
 */

static void load_block(u32 w1) {
    const struct Tile* tile = &sTiles[(w1 >> 24) & 7];
    struct Load* load = &sLoads[sNextLoad++ & 7];

    load->addr = sImage;
    load->tmem = tile->tmem;
    load->stride = 0;
}

static void load_tile(u32 w0, u32 w1) {
    struct Tile* tile = &sTiles[(w1 >> 24) & 7];
    struct Load* load = &sLoads[sNextLoad++ & 7];
    int uls = (w0 >> 14) & 0x3FF, ult = (w0 >> 2) & 0x3FF;

    load->stride = (sImageWidth << sImageSiz) >> 1;
    load->addr = sImage + ult * load->stride + ((uls << sImageSiz) >> 1);
    load->tmem = tile->tmem;
}

static void load_tlut(u32 w1) {
    const struct Tile* tile = &sTiles[(w1 >> 24) & 7];
    int count = ((w1 >> 14) & 0x3FF) + 1, bank = (tile->tmem - 256) >> 4, i;

    for (i = 0; i < count && bank < 16; i += 16, bank++) {
        if (bank >= 0) {
            sTlut[bank] = (const u16*) sImage + i;
        }
    }
}

static void set_tile(u32 w0, u32 w1) {
    struct Tile* tile = &sTiles[(w1 >> 24) & 7];

    tile->fmt = (w0 >> 21) & 7;
    tile->siz = (w0 >> 19) & 3;
    tile->line = (w0 >> 9) & 0x1FF;
    tile->tmem = w0 & 0x1FF;
    tile->palette = (w1 >> 20) & 15;
    tile->cmt = (w1 >> 18) & 3;
    tile->maskT = (w1 >> 14) & 15;
    tile->shiftT = (w1 >> 10) & 15;
    tile->cms = (w1 >> 8) & 3;
    tile->maskS = (w1 >> 4) & 15;
    tile->shiftS = w1 & 15;
}

static void set_matrix(u32 w0, u32 w1) {
    int flags = (w0 >> 16) & 0xFF;
    s32 m[4][4];

    read_matrix(m, SEGMENT(w1));
    if (flags & G_MTX_PROJECTION) {
        if (flags & G_MTX_LOAD) {
            memcpy(sProjection, m, sizeof(m));
            if (m[2][3] != 0) {
                // z = a * w + b, where w is the distance
                sFogA = -m[2][2];
                sFogB = m[3][2];
            }
        } else {
            matrix_multiply(sProjection, m, sProjection);
        }
    } else {
        if ((flags & G_MTX_PUSH) && sMatrixDepth < 10) {
            memcpy(sModelview[sMatrixDepth + 1], sModelview[sMatrixDepth], sizeof(m));
            sMatrixDepth++;
        }
        if (flags & G_MTX_LOAD) {
            memcpy(sModelview[sMatrixDepth], m, sizeof(m));
        } else {
            matrix_multiply(sModelview[sMatrixDepth], m, sModelview[sMatrixDepth]);
        }
        sDirty |= DIRTY_LIGHTS;
    }
    sDirty |= DIRTY_MATRIX;
}

static void move_mem(u32 w0, u32 w1) {
    int index = (w0 >> 16) & 0xFF;

    if (index == G_MV_VIEWPORT) {
        const Vp* vp = SEGMENT(w1);
        int hw = vp->vp.vscale[0] / 4, hh = vp->vp.vscale[1] / 4;
        int x = vp->vp.vtrans[0] / 4, y = vp->vp.vtrans[1] / 4;
        hw = (hw < 0) ? -hw : hw;
        hh = (hh < 0) ? -hh : hh;
        sViewport.x0 = x - hw;
        sViewport.x1 = x + hw;
        sViewport.y0 = y - hh;
        sViewport.y1 = y + hh;
        sDirty |= DIRTY_TRANSFORM;
    } else if (index >= G_MV_L0 && index <= G_MV_L7) {
        const Light* light = SEGMENT(w1);
        int i = (index - G_MV_L0) >> 1, j;
        for (j = 0; j < 3; j++) {
            sLights[i].col[j] = light->l.col[j];
            sLights[i].dir[j] = light->l.dir[j];
        }
        sDirty |= DIRTY_LIGHTS;
    }
}

static void move_word(u32 w0, u32 w1) {
    int offset = (w0 >> 8) & 0xFFFF;

    switch (w0 & 0xFF) {
        case G_MW_SEGMENT:
            // The menus use a segment that isn't loaded as noise, so it should be somewhere in RAM
            sSegments[(offset >> 2) & 15] = w1 ? w1 : 0x02000000;
            break;
        case G_MW_NUMLIGHT:
            sNumLights = ((w1 & 0xFFF) >> 5) - 1;
            sNumLights = (sNumLights < 0) ? 0 : (sNumLights > 7) ? 7 : sNumLights;
            sDirty |= DIRTY_LIGHTS;
            break;
        case G_MW_FOG:
            sFogMul = w1 >> 16;
            sFogOffset = w1;
            break;
        case G_MW_LIGHTCOL:
            if ((offset & 0x1F) == 0) {
                int i = (offset >> 5) & 7;
                sLights[i].col[0] = w1 >> 24;
                sLights[i].col[1] = w1 >> 16;
                sLights[i].col[2] = w1 >> 8;
            }
            break;
    }
}

/**
 * Whether a command depends on what was drawn before, or changes how it should look.
 */
static int ends_image(u32 command) {
    switch (command) {
        case G_MTX:
        case G_MOVEMEM:
        case (u8) G_SETOTHERMODE_H:
        case (u8) G_SETOTHERMODE_L:
        case (u8) G_TRI1:
        case (u8) G_TRI2:
        case (u8) G_QUAD:
        case G_FILLRECT:
        case G_SETSCISSOR:
        case G_SETCOMBINE:
        case G_SETPRIMCOLOR:
        case G_SETENVCOLOR:
        case G_SETCIMG:
            return 1;
    }
    return 0;
}

static ITCM void run_display_list(const Gfx* list) {
    const Gfx* stack[18];
    int depth = 0;

    while (1) {
        u32 w0 = list->words.w0, w1 = list->words.w1;
        list++;

        if (sImageRect.active && ends_image(w0 >> 24)) {
            flush_image();
        }
        switch ((u8) (w0 >> 24)) {
            case G_MTX:
                set_matrix(w0, w1);
                break;
            case G_MOVEMEM:
                move_mem(w0, w1);
                break;
            case G_VTX:
                load_vertices(SEGMENT(w1), (w0 >> 17) & 0x7F, (w0 >> 10) & 0x3F);
                break;
            case G_DL:
                if (((w0 >> 16) & 0xFF) == G_DL_PUSH && depth < 18) {
                    stack[depth++] = list;
                }
                list = SEGMENT(w1);
                break;
            case (u8) G_ENDDL:
                if (depth == 0) {
                    return;
                }
                list = stack[--depth];
                break;
            case (u8) G_TRI2:
                draw_triangle((w0 >> 17) & 0x7F, (w0 >> 9) & 0x7F, (w0 >> 1) & 0x7F);
                // fallthrough
            case (u8) G_TRI1:
                draw_triangle((w1 >> 17) & 0x7F, (w1 >> 9) & 0x7F, (w1 >> 1) & 0x7F);
                break;
            case (u8) G_QUAD: {
                int a = (w1 >> 25) & 0x7F, b = (w1 >> 17) & 0x7F, c = (w1 >> 9) & 0x7F, d = (w1 >> 1) & 0x7F;
                draw_triangle(a, b, c);
                draw_triangle(a, c, d);
                break;
            }
            case (u8) G_CULLDL:
                if (is_culled((w0 & 0xFFFFFF) / 40, (w1 / 40) - 1)) {
                    if (depth == 0) {
                        return;
                    }
                    list = stack[--depth];
                }
                break;
            case (u8) G_POPMTX:
                if (sMatrixDepth > 0) {
                    sMatrixDepth--;
                }
                sDirty |= DIRTY_MATRIX | DIRTY_LIGHTS;
                break;
            case (u8) G_MOVEWORD:
                move_word(w0, w1);
                break;
            case (u8) G_TEXTURE:
                sTextureScaleS = w1 >> 16;
                sTextureScaleT = w1 & 0xFFFF;
                sTextureScaleS += sTextureScaleS == 0xFFFF;
                sTextureScaleT += sTextureScaleT == 0xFFFF;
                sTextureTile = (w0 >> 8) & 7;
                sTextureOn = w0 & 0xFF;
                sDirty |= DIRTY_MATERIAL;
                break;
            case (u8) G_SETOTHERMODE_H: {
                u32 mask = ((1u << (w0 & 0xFF)) - 1) << ((w0 >> 8) & 0xFF);
                sOtherModeH = (sOtherModeH & ~mask) | w1;
                sDirty |= DIRTY_MATERIAL;
                break;
            }
            case (u8) G_SETOTHERMODE_L: {
                u32 mask = ((1u << (w0 & 0xFF)) - 1) << ((w0 >> 8) & 0xFF);
                sOtherModeL = (sOtherModeL & ~mask) | w1;
                sDirty |= DIRTY_MATERIAL;
                break;
            }
            case (u8) G_SETGEOMETRYMODE:
                sGeometryMode |= w1;
                sDirty |= DIRTY_MATERIAL;
                break;
            case (u8) G_CLEARGEOMETRYMODE:
                sGeometryMode &= ~w1;
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_TEXRECT:
            case G_TEXRECTFLIP:
                texture_rect(w0, w1, list[0].words.w1, list[1].words.w1, (u8) (w0 >> 24) == G_TEXRECTFLIP);
                list += 2;
                break;
            case G_FILLRECT:
                fill_rect(w0, w1);
                break;
            case G_SETSCISSOR:
                sScissor.x0 = (w0 >> 14) & 0x3FF;
                sScissor.y0 = (w0 >> 2) & 0x3FF;
                sScissor.x1 = (w1 >> 14) & 0x3FF;
                sScissor.y1 = (w1 >> 2) & 0x3FF;
                sDirty |= DIRTY_TRANSFORM;
                break;
            case G_SETTIMG:
                sImage = SEGMENT(w1);
                sImageSiz = (w0 >> 19) & 3;
                sImageWidth = (w0 & 0xFFF) + 1;
                break;
            case G_SETTILE:
                set_tile(w0, w1);
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_SETTILESIZE: {
                struct Tile* tile = &sTiles[(w1 >> 24) & 7];
                tile->uls = (w0 >> 12) & 0xFFF;
                tile->ult = w0 & 0xFFF;
                tile->lrs = (w1 >> 12) & 0xFFF;
                tile->lrt = w1 & 0xFFF;
                sDirty |= DIRTY_MATERIAL;
                break;
            }
            case G_LOADBLOCK:
                load_block(w1);
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_LOADTILE:
                load_tile(w0, w1);
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_LOADTLUT:
                load_tlut(w1);
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_SETCOMBINE:
                sCombine0 = w0;
                sCombine1 = w1;
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_SETPRIMCOLOR:
                sPrimColor = w1;
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_SETENVCOLOR:
                sEnvColor = w1;
                sDirty |= DIRTY_MATERIAL;
                break;
            case G_SETFOGCOLOR:
                sFogColor = w1;
                break;
            case G_SETFILLCOLOR:
                sFillColor = w1;
                break;
            case G_SETCIMG:
                sColorImage = w1;
                break;
            case G_SETZIMG:
                sDepthImage = w1;
                break;
        }
    }
}

/**
 * The fog of the N64 depends on Z / W, while the DS uses a table for ranges of W.
 */
static void update_fog(void) {
    s32 mul = (s16) sFogMul, offset = (s16) sFogOffset;
    int i;

    GX_FOG_COLOR = (sFogColor >> 27) | (((sFogColor >> 19) & 31) << 5) | (((sFogColor >> 11) & 31) << 10) | (31 << 16);
    GX_FOG_OFFSET = 0;
    for (i = 0; i < 32; i++) {
        // Each step is 128 units of W, which is scaled by a half
        s32 w = (i + 1) * 256;
        s64 z = (s64) sFogA + sFogB / w;
        s32 density = (s32) ((z * mul) >> 16) + offset;
        GX_FOG_TABLE[i] = (density < 0) ? 0 : (density > 255) ? 127 : density >> 1;
    }
}

void nds_renderer_init(void) {
    int i;

    sStagingSize = nds_is_dsi() ? STAGING_SIZE_DSI : STAGING_SIZE_DS;
    sStaging = nds_alloc(sStagingSize);
    sSegments[2] = 0x02000000;
    for (i = MAX_TEXTURES - 1; i >= 0; i--) { // the first ones are used first
        sTextures[i].next = sFreeTextures;
        sFreeTextures = &sTextures[i];
    }
    GX_CLEAR_COLOR = (31 << 16) | (63 << 24);
    GX_CLEAR_DEPTH = 0x7FFF;
    // Textures, alpha blending and fog that starts at a depth of 0 with the largest steps
    GX_CONTROL = (1 << 0) | (1 << 3) | (1 << 7);
}

void* nds_scratch(size_t size) {
    return (size <= sStagingSize) ? sStaging : NULL;
}

void nds_renderer_draw(const void* displayList) {
    sFrame++;
    sFailedSize = 0xFFFFFFFF;
    free_retired_textures();
    sMatrixDepth = 0;
    sDepthSeen = 0;
    sFrontLayer = FRONT_LAYER;
    sBackLayer = BACK_LAYER;
    sDirty = DIRTY_ALL;
    sInTriangles = 0;
    sFogMul = 0;
    sFogOffset = 0;
    sScissor.x0 = sScissor.y0 = 0;
    sScissor.x1 = SCREEN_W;
    sScissor.y1 = SCREEN_H;
    sViewport.x0 = sViewport.y0 = 0;
    sViewport.x1 = SCREEN_W;
    sViewport.y1 = SCREEN_H;
    memset(sVertices, 0, sizeof(sVertices));
    memset(sLoads, 0, sizeof(sLoads));

    GX_MTX_MODE = 2;
    GX_MTX_IDENTITY = 0;

    run_display_list(displayList);
    flush_image();

    if (sFogMul != 0) {
        update_fog();
    }
    flush_uploads();
    GX_SWAP = 3; // draw translucent polygons in order and use W as depth
}
