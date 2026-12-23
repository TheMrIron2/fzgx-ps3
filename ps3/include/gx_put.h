// The GX registers that materials set, for the GX library, the game's state cache (gxcache.c) and the recorded materials
// (ps3/gx/material.c). The library keeps most of them in *gx as the words it writes; ps3_gx_regs has the others. No other
// code writes them, so a write that leaves the word as it is can be left out.
#ifndef PS3_GX_PUT_H
#define PS3_GX_PUT_H

#include <stdbool.h>

#include <dolphin/gx.h>
#include <dolphin/gx/GXPriv.h>

typedef struct Ps3GxRegs {
    u32 xf[0x58]; // from address 0x1000; those that ps3_gx_put and the library's functions for them write
    u32 ind[16];  // BP 0x10: a stage's indirect texture command
    u32 konst[8]; // BP 0xE0 with bit 23: the constant colours, two words each
    u32 tex[8][5]; // a map's mode 0, mode 1, image 0, image 3 and palette
    u32 color[4][2]; // BP 0xE0 without bit 23: the TEV colours
    u32 projection[7];
} Ps3GxRegs;

extern Ps3GxRegs ps3_gx_regs; // GXTev.c; all ones until written
extern u32 ps3_gx_matrices[0x600]; // GXTransform.c: XF memory up to the lights; NaNs until written

// What a write of the word needs beside the store.
typedef enum Ps3GxPut {
    PUT_BP,     // a BP register, whose number is in the word
    PUT_ORDER,  // the same, for the orders: the texture sizes by coordinate depend on them
    PUT_XF,     // in ps3_gx_regs.xf
    PUT_MATIDX, // gx->matIdxA or B: a CP and an XF register
    PUT_GENMODE, // __GXSetDirtyState writes it
    PUT_KINDS
} Ps3GxPut;

// The recorded material whose registers are all set, for material.c. Each other write of a register that ps3_gx_put or
// Ps3GxRegs has forgets it.
extern const void* ps3_material_last; // GXTev.c
#define PS3_MATERIAL_FORGET() (ps3_material_last = NULL)

// While true, ps3_gx_put and its like only tell material.c.
extern bool ps3_material_recording;
void ps3_material_put(Ps3GxPut kind, u32* at, u32 mask, u32 value);
void ps3_material_order(u32 stage, u32 map, bool coord);
void ps3_material_texture(u32 map);

static inline void ps3_gx_store(Ps3GxPut kind, u32* at, u32 v)
{
    u32 changed = *at ^ v;

    *at = v;
    switch (kind) {
    case PUT_ORDER:
        gx->dirtyState |= 1;
        // fall through
    case PUT_BP:
        GX_WRITE_RAS_REG(v);
        gx->bpSentNot = 0;
        break;
    case PUT_XF:
        GX_WRITE_XF_REG(at - ps3_gx_regs.xf, v);
        gx->bpSentNot = 1;
        break;
    case PUT_MATIDX: {
        u32 b = at == &gx->matIdxB;

        GX_WRITE_U8(GX_LOAD_CP_REG);
        GX_WRITE_U8(b ? 0x40 : 0x30);
        GX_WRITE_U32(v);
        GX_WRITE_XF_REG(0x18 + b, v);
        gx->bpSentNot = 1;
        break;
    }
    default:
        // Bits 16 to 18, the indirect stages, also have a part in the BP mask.
        // The stages' counts, bits 10 to 13 and 16 to 18, tell which orders count.
        gx->dirtyState |= ((changed & 0x70000) ? 6 : 4) | ((changed & 0x73C00) != 0);
        break;
    }
}

// Sets the bits of mask in the word at to those of value.
static inline void ps3_gx_put(Ps3GxPut kind, u32* at, u32 mask, u32 value)
{
    if (ps3_material_recording) {
        ps3_material_put(kind, at, mask, value);
    } else {
        u32 v = (*at & ~mask) | value;

        if (v != *at) {
            PS3_MATERIAL_FORGET();
            ps3_gx_store(kind, at, v);
        }
    }
}

// Loads a texture object (__GXTexObjInt) into a map. What the library also does is about the GameCube's texture memory.
static inline void ps3_gx_texture(const u32* object, u32 map)
{
    u32 id = map << 24, *was = ps3_gx_regs.tex[map], v;

    id = (id & 0x03000000) | ((id & 0x04000000) << 3) | 0x80000000;
#define PS3_TEX_WORD(k, word, reg)                                                                      \
    v = ((word) & 0xFFFFFF) | (id + ((reg) << 24));                                                     \
    if (v != was[k]) {                                                                                  \
        was[k] = v;                                                                                     \
        GX_WRITE_RAS_REG(v);                                                                            \
    }
    PS3_TEX_WORD(0, object[0], 0x00u)
    PS3_TEX_WORD(1, object[1], 0x04u)
    PS3_TEX_WORD(2, object[2], 0x08u)
    if (((gx->tImage0[map] ^ v) & 0xFFFFF) | ((gx->tMode0[map] ^ was[0]) & 15)) {
        gx->dirtyState |= 1;
    }
    gx->tImage0[map] = v;
    gx->tMode0[map] = was[0];
    PS3_TEX_WORD(3, object[3], 0x14u)
    if (!(((const u8*) object)[31] & 2)) {
        const u32* region = (const u32*) gx->tlutRegionCallback(object[6]);

        PS3_TEX_WORD(4, region[1], 0x18u)
    }
#undef PS3_TEX_WORD
    gx->bpSentNot = 0;
}

// Loads n words, a constant, at XF address at, unless they are what was there: was. Most of the game's are, and each
// that is not sent also saves the GP's work with it. Returns whether it did.
static inline __attribute__((always_inline)) bool ps3_gx_xf(u32 at, u32* was, const u32* v, u32 n)
{
    u32 w[16], i, differs = 0;
    u8* p;

#pragma GCC unroll 16
    for (i = 0; i < n; i++) {
        w[i] = v[i];
        differs |= w[i] ^ was[i];
    }
    if (differs == 0) {
        return false;
    }
    p = __GXPipeBegin();
    __GXPipeSt8(p, 0x10);
    __GXPipeSt32(p + 1, at | (n - 1) << 16);
#pragma GCC unroll 16
    for (i = 0; i < n; i++) {
        was[i] = w[i];
        __GXPipeSt32(p + 5 + 4 * i, w[i]);
    }
    __GXPipeEnd(p + 5 + 4 * n);
    return true;
}

static inline __attribute__((always_inline)) bool ps3_gx_matrix(u32 at, const void* v, u32 n)
{
    return ps3_gx_xf(at, &ps3_gx_matrices[at], v, n);
}

#endif
