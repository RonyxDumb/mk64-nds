#ifndef NDS_MAIN_H
#define NDS_MAIN_H

#include <ultra64.h>

// Restore the variables of a code segment to their initial state, like the N64 does by loading it again
void nds_reset_racing_segment(void);
void nds_reset_ending_segment(void);

// Data that is always in RAM can be used without copying it
void* nds_rom_to_ram(const void* romAddr);

// Number of VBlanks since the previous call, within the limits of what the game can catch up with
int nds_elapsed_ticks(void);

#endif // NDS_MAIN_H
