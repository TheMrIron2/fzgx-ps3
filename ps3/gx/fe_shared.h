// The command reader on an SPU (fespu.c) between the GX library's ring and the GP thread's (fifo.c). Both sides are
// big-endian; stdint types only. Every address is below 4 GB, as all user addresses on the PS3.
#ifndef PS3_GX_FE_SHARED_H
#define PS3_GX_FE_SHARED_H

#include <stdint.h>

// The port's own commands, opcodes the GameCube does not have: a copy into game memory (gp_post_copy), and a memory range
// the CPU rewrote (gp_post_mem_changed).
#define OP_PS3_COPY 0x7D
#define OP_PS3_MEM_CHANGED 0x7E

#define FE_REGIONS 8

// Positions count the bytes of a stream, modulo 2^32. Each 128-byte line has one side that writes it.
typedef struct FeShared {
    // PPU.
    uint32_t in_head;  // bytes the game wrote
    uint32_t out_tail; // bytes the GP thread is done with
    uint32_t in_ea, in_size, out_ea, out_size; // the rings; their sizes are powers of two
    uint32_t regions_ea; // mem.c's table of the game's memory
    uint32_t ppu_pad[25];

    // SPU. Written after the output it counts.
    uint32_t in_tail;  // bytes read. Equal to in_head only once all they change is in the output
    uint32_t out_head; // bytes of output
    uint32_t commands, kept; // register writes read, and passed on
    uint32_t idle_us;        // waits for the game or the GP thread
    uint32_t bad;            // commands dropped: an address that maps to nothing, or a size no command has
    uint32_t spu_pad[26];
} __attribute__((aligned(128))) FeShared;

typedef struct FeRegion {
    uint32_t base, size, phys;
} FeRegion;

#endif
