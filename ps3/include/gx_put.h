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
} Ps3GxRegs;

extern Ps3GxRegs ps3_gx_regs; // GXTev.c; all ones until written

// What a write of the word needs beside the store.
typedef enum Ps3GxPut {
    PUT_BP,     // a BP register, whose number is in the word
    PUT_XF,     // in ps3_gx_regs.xf
    PUT_MATIDX, // gx->matIdxA or B: a CP and an XF register
    PUT_GENMODE, // __GXSetDirtyState writes it
    PUT_KINDS
} Ps3GxPut;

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
        gx->dirtyState |= (changed & 0x70000) ? 6 : 4;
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
    gx->tMode0[map] = v;
    PS3_TEX_WORD(1, object[1], 0x04u)
    PS3_TEX_WORD(2, object[2], 0x08u)
    gx->tImage0[map] = v;
    PS3_TEX_WORD(3, object[3], 0x14u)
    if (!(((const u8*) object)[31] & 2)) {
        const u32* region = (const u32*) gx->tlutRegionCallback(object[6]);

        PS3_TEX_WORD(4, region[1], 0x18u)
    }
#undef PS3_TEX_WORD
    gx->dirtyState |= 1;
    gx->bpSentNot = 0;
}

#endif
