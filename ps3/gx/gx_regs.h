// The GameCube GP's commands and registers, as in Dolphin's VideoCommon: for the GP thread (gp.c) and the command reader
// on an SPU (fespu.c), so stdint types only.
#ifndef PS3_GX_GX_REGS_H
#define PS3_GX_GX_REGS_H

#include <stdint.h>

#define OP_NOP 0x00
#define OP_LOAD_CP 0x08
#define OP_LOAD_XF 0x10
#define OP_LOAD_INDX_A 0x20
#define OP_LOAD_INDX_D 0x38
#define OP_CALL_DL 0x40
#define OP_METRICS 0x44
#define OP_INVL_VC 0x48
#define OP_LOAD_BP 0x61
#define OP_DRAW 0x80

// CP registers.
#define CP_MATINDEX_A 0x30
#define CP_MATINDEX_B 0x40
#define CP_VCD_LO 0x50
#define CP_VCD_HI 0x60
#define CP_VAT_A 0x70
#define CP_VAT_B 0x80
#define CP_VAT_C 0x90
#define CP_ARRAY_BASE 0xA0
#define CP_ARRAY_STRIDE 0xB0

// XF memory and registers (addresses 0x1000 and up).
#define XF_MEM_SIZE 0x680
#define XF_NRM_MTX 0x400
#define XF_DUALTEX_MTX 0x500
#define XF_LIGHTS 0x600
#define XF_REG_BASE 0x1000
#define XF_REG_COUNT 0x58

// BP registers with side effects.
#define BP_SCISSOR_0 0x20 // the upper left corner; none of these two has one
#define BP_SCISSOR_1 0x21
#define BP_PE_DONE 0x45
#define BP_PE_TOKEN 0x47
#define BP_PE_TOKEN_INT 0x48
#define BP_EFB_COPY 0x52
#define BP_LOAD_TLUT1 0x65
#define BP_TEX_INVALIDATE 0x66
#define BP_TEV_REGISTER 0xE0
#define BP_MASK 0xFE

// The BP registers whose write does more than store the value (gp.c's bp_write).
static inline int bp_has_effect(uint32_t reg)
{
    return reg == BP_PE_DONE || reg == BP_PE_TOKEN || reg == BP_PE_TOKEN_INT || reg == BP_EFB_COPY ||
           reg == BP_LOAD_TLUT1 || reg == BP_TEX_INVALIDATE;
}

// Texture coordinate n's count bit and format, from VAT A to C.
static inline void gx_tex_format(uint32_t a, uint32_t b, uint32_t c, int n, uint32_t* count, uint32_t* fmt)
{
    static const uint8_t word[8] = { 0, 1, 1, 1, 1, 2, 2, 2 };
    static const uint8_t shift[8] = { 21, 0, 9, 18, 27, 5, 14, 23 };
    uint32_t v = word[n] == 0 ? a : word[n] == 1 ? b : c;

    *count = (v >> shift[n]) & 1;
    *fmt = (v >> (shift[n] + 1)) & 7;
}

// Bytes of a vertex in a stream or display list, from the VCD and VAT.
static inline uint32_t gx_vertex_size(uint32_t lo, uint32_t hi, uint32_t a, uint32_t b, uint32_t c)
{
    // Bytes per component: u8, s8, u16, s16, f32.
    static const uint8_t comp_size[8] = { 1, 1, 2, 2, 4, 0, 0, 0 };
    // Direct colours: RGB565, RGB8, RGBX8, RGBA4, RGBA6, RGBA8.
    static const uint8_t color_size[8] = { 2, 3, 4, 2, 3, 4, 0, 0 };
    uint32_t size = 0, t;
    int i;

    // Matrix indices: one byte each, direct only.
    for (i = 0; i < 9; i++) {
        size += (lo >> i) & 1;
    }
    t = (lo >> 9) & 3;
    if (t == 1) {
        size += comp_size[(a >> 1) & 7] * ((a & 1) ? 3 : 2);
    } else if (t >= 2) {
        size += t - 1;
    }
    t = (lo >> 11) & 3;
    if (t != 0) {
        int nbt = (a >> 9) & 1;

        if (t == 1) {
            size += comp_size[(a >> 10) & 7] * (nbt ? 9 : 3);
        } else {
            // NBT with NormalIndex3 has an index for each of the three vectors.
            size += (t - 1) * ((nbt && (a >> 31)) ? 3 : 1);
        }
    }
    for (i = 0; i < 2; i++) {
        t = (lo >> (13 + 2 * i)) & 3;
        if (t == 1) {
            size += color_size[(a >> (14 + 4 * i)) & 7];
        } else if (t >= 2) {
            size += t - 1;
        }
    }
    for (i = 0; i < 8; i++) {
        uint32_t count, fmt;

        t = (hi >> (2 * i)) & 3;
        if (t == 1) {
            gx_tex_format(a, b, c, i, &count, &fmt);
            size += comp_size[fmt] * (count ? 2 : 1);
        } else if (t >= 2) {
            size += t - 1;
        }
    }
    return size;
}

// Whether a draw of this opcode shows nothing: a shape with an area whose vertices are all the same. size: gx_vertex_size,
// p: the vertices. The game sends eight such before each sprite of an engine's flame.
static inline int gx_draw_is_empty(uint32_t op, uint32_t count, uint32_t size, const uint8_t* p)
{
    const uint32_t n = (count - 1) * size;
    uint32_t i;

    // Lines and points have no area anyway.
    if (((op >> 3) & 7) > 4 || count < 2) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        if (p[i] != p[i + size]) {
            return 0;
        }
    }
    return 1;
}

#endif
