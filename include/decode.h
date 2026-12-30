#ifndef _FUNCTIONS_H_
#define _FUNCTIONS_H_

#include <common_structs.h>

// Decompressed size, stored in big endian in the header
#ifdef TARGET_NDS
#define MIO0_SIZE(addr) __builtin_bswap32(*(u32*) ((uintptr_t) (addr) + 4))
#else
#define MIO0_SIZE(addr) (*(u32*) ((addr) + 4))
#endif

void mio0decode(u8* arg0, u8* arg1);

// Unused mio0decode function.
void func_80040030(u8* arg0, u8* arg1);

#endif
