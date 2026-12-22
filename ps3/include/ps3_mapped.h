// The machine table, which the original maps at 0x23800000 with the GameCube's page tables (av/mmu.c). The PS3 leaves it
// where it was loaded, and PS3_MAPPED turns an address in the mapping into the real one.
#ifndef PS3_MAPPED_H
#define PS3_MAPPED_H

#include <types.h>

extern u32 ps3_mapped_table;

#define PS3_MAPPED(address) ((u32) (address) - 0x23800000u + ps3_mapped_table)

#endif
