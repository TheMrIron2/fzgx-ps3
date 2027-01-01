// The command reader on an SPU (fespu.c) between the GX library's ring and the GP thread's (fifo.c). Both sides are
// big-endian; stdint types only. Every address is below 4 GB, as all user addresses on the PS3.
#ifndef PS3_GX_FE_SHARED_H
#define PS3_GX_FE_SHARED_H

#include <stdint.h>

#include "gx_regs.h"
#include "spu_load.h"

// The port's own commands, opcodes the GameCube does not have: the reader starts or stops (gp_use_reader), a copy into
// game memory (gp_post_copy), a memory range the CPU rewrote (gp_post_mem_changed), and the start and end of a group of
// draws (ps3_gx_veil, ps3_gx_glow).
// Only from the reader, before a list, with a word: whether the list is solid is to go to fe_tell with that word.
#define OP_PS3_ASK 0x76
// Only from the reader, before a list, with two words: a hash of the registers that say how it is drawn, but for the matrices,
// the lights and the TEV's colours (fespu.c, setup_word). Equal words, equal registers.
#define OP_PS3_SETUP 0x75
// ps3_gx_scene_end
#define OP_PS3_SCENE_END 0x77
// ps3_gx_wipe
#define OP_PS3_WIPE 0x78
// 0x79, only from the reader (FE_UNSEEN_MARK): the list after it has nothing in the picture.
#define OP_PS3_UNSEEN 0x79
#define OP_PS3_GLOW 0x7A
#define OP_PS3_VEIL 0x7B
#define OP_PS3_READER 0x7C
#define OP_PS3_COPY 0x7D
#define OP_PS3_MEM_CHANGED 0x7E

#define FE_REGIONS 8
#define FE_SOLID_BITS 13

// Why the held parts are drawn: a draw that is clear or tests depths another way, one without a box, another view, vertices in
// the stream, a register write with an effect, a part that may not pass them, no place for more, the game's pause, or else.
enum { FE_WHY_CLEAR, FE_WHY_BOX, FE_WHY_VIEW, FE_WHY_STREAM, FE_WHY_EFFECT, FE_WHY_NEAR, FE_WHY_FULL, FE_WHY_IDLE, FE_WHY_OTHER, FE_WHYS };
// Only what is this wide (fe_sort.h) and this far waits: a machine is 4 units before the camera.
#define FE_SORT_WIDE 0.15f
#define FE_SORT_FAR 60.0f
#define FE_SORT_LOOKS 100 // of some 2 us each

// Positions count the bytes of a stream, modulo 2^32. Each 128-byte line has one side that writes it.
// Where the reader's time goes: waits for the stream and the output's transfers, the tests of a list, the looks at whether it was
// written since, reading a list, and sending registers. What is left is taking the stream apart.
enum { FE_PART_STREAM, FE_PART_TEST, FE_PART_HOLDS, FE_PART_LIST, FE_PART_SEND, FE_PARTS };

typedef struct FeShared {
    // PPU.
    uint32_t in_head;  // bytes the game wrote
    uint32_t out_tail; // bytes the GP thread is done with
    uint32_t in_ea, in_size, out_ea, out_size; // the rings; their sizes are powers of two
    uint32_t regions_ea; // mem.c's table of the game's memory
    // Odd: the reader runs, from in_head at the change on, with the registers at registers_ea; even: it rests. The PPU adds
    // one to change it, and the SPU answers in done.
    uint32_t turn, registers_ea;
    uint32_t boxes_ea; // FeBox[2 << FE_BOX_LINE_BITS]
    uint32_t pages_ea; // the number of the last write to each 4 KB of physical memory (mem.c)
    uint32_t unseen;   // FE_UNSEEN_*
    uint32_t sort;     // far parts last (fe_sort.h)
    uint32_t solids_ea; // uint32_t[1 << FE_SOLID_BITS]: the words of the lists that were solid, each at its upper bits
    uint32_t facings_ea; // FeFacing[2 << FE_BOX_LINE_BITS], as the boxes
    uint32_t ppu_pad[17];

    // SPU. Written after the output it counts.
    uint32_t in_tail;  // bytes read. Equal to in_head only once all they change is in the output
    uint32_t out_head; // bytes of output
    uint32_t commands, kept; // register writes read, and passed on
    uint32_t idle_us;        // waits for the game or the GP thread
    uint32_t bad;            // commands dropped: an address that maps to nothing, or a size no command has
    uint32_t done;           // the turn that the SPU has taken up
    uint32_t lists, unseen_lists; // lists called, and those with nothing in the picture
    SpuLoad load;
    uint32_t held;     // parts that waited for nearer ones
    uint32_t why[FE_WHYS]; // how often they were drawn for each reason
    uint32_t empty_draws; // gx_draw_is_empty
    uint32_t away_lists;  // those of unseen_lists that are in the picture, but face away
    uint32_t parts[FE_PARTS]; // ticks at each part of the work (fespu.c), so far
    uint32_t spu_pad[18 - FE_WHYS - FE_PARTS];
} __attribute__((aligned(128))) FeShared;

typedef struct FeRegion {
    uint32_t base, size, phys;
} FeRegion;

// What the reader does with a list that has nothing in the picture: passes it on like any, drops it, or, to check itself,
// says so in front of it.
enum { FE_UNSEEN_DRAW, FE_UNSEEN_DROP, FE_UNSEEN_MARK };

// The box around the positions of a display list of triangles, which the GP thread makes when it converts the list. Two
// lists share a 128-byte line, so that the SPU gets both in one piece; check says whether it was half written.
#define FE_BOX_LINE_BITS 12
#define FE_BOX_ANY_MATRIX 0x80000000u // the matrix that XF register 0x18 names
typedef struct FeBox {
    uint32_t paddr, size;
    uint32_t format; // fe_format
    uint32_t base, stride_vat; // the position's array, 0 when the list has the positions; the stride, times 8, and the VAT
    uint32_t stamp;  // no write to the memory it was made from has a later number
    uint32_t read_at, read_size; // what was read of the array
    uint32_t matrices; // bit n: matrix 3n is used by some vertex; bits 21-30: fe_sort.h's hollow
    float center[3], half[3];
    uint32_t check;
} __attribute__((aligned(16))) FeBox;

// The directions that the triangles of a box's list face, for fe_facing.h. In the same places as the boxes.
typedef struct FeFacing {
    float axis[3];      // about the middle of them, of length 1
    float cosine, sine; // of the largest angle from there to a triangle's normal
    float least, most;  // how far the triangles' planes are from the box's center, along their normals
    uint32_t check;     // fe_facing_check: made for the box that is there
} __attribute__((aligned(16))) FeFacing;

// The registers as the reader keeps them (fespu.c).
#define FE_BP_SLOTS 272 // 256-271: the TEV registers 0xE0-0xE7 by their set, then register
#define FE_XF_WORDS (XF_MEM_SIZE + XF_REG_COUNT)
typedef struct FeRegisters {
    uint32_t bp[256], slots[FE_BP_SLOTS], cp[256], xf[FE_XF_WORDS];
    uint32_t bp_mask;
    uint32_t pad[27];
} __attribute__((aligned(128))) FeRegisters;

#endif
