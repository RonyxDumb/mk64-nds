#ifndef NDS_GX_H
#define NDS_GX_H

/**
 * The few DS registers that the renderer uses. libnds can't be included here, because its types
 * conflict with those of libultra.
 */

#define REG16(addr) (*(volatile u16*) (addr))
#define REG32(addr) (*(volatile u32*) (addr))

#define GX_CONTROL REG16(0x04000060)
#define GX_CLEAR_COLOR REG32(0x04000350)
#define GX_CLEAR_DEPTH REG16(0x04000354)
#define GX_FOG_COLOR REG32(0x04000358)
#define GX_FOG_OFFSET REG16(0x0400035C)
#define GX_FOG_TABLE ((volatile u8*) 0x04000360)
#define GX_STATUS REG32(0x04000600)

#define GX_MTX_MODE REG32(0x04000440)
#define GX_MTX_LOAD REG32(0x04000458)
#define GX_MTX_IDENTITY REG32(0x04000454)
#define GX_COLOR REG32(0x04000480)
#define GX_TEXCOORD REG32(0x04000488)
#define GX_VTX_16 REG32(0x0400048C)
#define GX_POLY_ATTR REG32(0x040004A4)
#define GX_TEXIMAGE REG32(0x040004A8)
#define GX_TEXPLTT REG32(0x040004AC)
#define GX_BEGIN REG32(0x04000500)
#define GX_SWAP REG32(0x04000540)
#define GX_VIEWPORT REG32(0x04000580)

#define GX_TEX_A3I5 1
#define GX_TEX_PAL16 3
#define GX_TEX_PAL256 4
#define GX_TEX_A5I3 6
#define GX_TEX_RGB 7

#endif // NDS_GX_H
