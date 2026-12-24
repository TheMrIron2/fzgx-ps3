// The command reader on an SPU (fespu.c) between the GX library's ring and the GP thread's (fifo.c). Both sides are
// big-endian; stdint types only. Every address is below 4 GB, as all user addresses on the PS3.
#ifndef PS3_GX_FE_SHARED_H
#define PS3_GX_FE_SHARED_H

#include <stdint.h>

#include "gx_regs.h"

// The port's own commands, opcodes the GameCube does not have: the reader starts or stops (gp_use_reader), a copy into
// game memory (gp_post_copy), a memory range the CPU rewrote (gp_post_mem_changed), and the start and end of a group of
// draws (ps3_gx_veil, ps3_gx_glow).
#define OP_PS3_GLOW 0x7A
#define OP_PS3_VEIL 0x7B
#define OP_PS3_READER 0x7C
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
    // Odd: the reader runs, from in_head at the change on, with the registers at registers_ea; even: it rests. The PPU adds
    // one to change it, and the SPU answers in done.
    uint32_t turn, registers_ea;
    uint32_t ppu_pad[23];

    // SPU. Written after the output it counts.
    uint32_t in_tail;  // bytes read. Equal to in_head only once all they change is in the output
    uint32_t out_head; // bytes of output
    uint32_t commands, kept; // register writes read, and passed on
    uint32_t idle_us;        // waits for the game or the GP thread
    uint32_t bad;            // commands dropped: an address that maps to nothing, or a size no command has
    uint32_t done;           // the turn that the SPU has taken up
    uint32_t spu_pad[25];
} __attribute__((aligned(128))) FeShared;

typedef struct FeRegion {
    uint32_t base, size, phys;
} FeRegion;

// The registers as the reader keeps them (fespu.c).
#define FE_BP_SLOTS 272 // 256-271: the TEV registers 0xE0-0xE7 by their set, then register
#define FE_XF_WORDS (XF_MEM_SIZE + XF_REG_COUNT)
typedef struct FeRegisters {
    uint32_t bp[256], slots[FE_BP_SLOTS], cp[256], xf[FE_XF_WORDS];
    uint32_t bp_mask;
    uint32_t pad[27];
} __attribute__((aligned(128))) FeRegisters;

#endif
