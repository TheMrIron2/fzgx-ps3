// Copyright 2026 Dolphin Emulator Project
// Licensed under GPLv2+; refer to the license.txt file included.

// GameCube TEV as an RSX fragment program, from DolphinPS3's TevGen: float math, as Dolphin's old float TEV.
// The konst colours, register start values and fog values arrive as interpolants, so they are not part of the code.
#ifndef PS3_GX_TEVGEN_H
#define PS3_GX_TEVGEN_H

#include "fpgen.h"

// Colour inputs, GX_CC_*.
enum {
    CC_CPREV, CC_APREV, CC_C0, CC_A0, CC_C1, CC_A1, CC_C2, CC_A2, CC_TEXC, CC_TEXA, CC_RASC, CC_RASA, CC_ONE,
    CC_HALF, CC_KONST, CC_ZERO
};
// Alpha inputs, GX_CA_*.
enum { CA_APREV, CA_A0, CA_A1, CA_A2, CA_TEXA, CA_RASA, CA_KONST, CA_ZERO };
enum { TB_ZERO, TB_ADDHALF, TB_SUBHALF };
enum { TS_1, TS_2, TS_4, TS_HALF };
enum { RAS_COL0, RAS_COL1, RAS_ZERO };
enum { FOG_NO, FOG_RATIO, FOG_UNIT }; // fog_ratio

// GX fog types (BP fog param 3 fsel).
enum { FOG_NONE = 0, FOG_LINEAR = 2, FOG_EXP = 4, FOG_EXP2 = 5, FOG_REV_EXP = 6, FOG_REV_EXP2 = 7 };
// Z texture op and type (BP 0xF5).
enum { ZT_DISABLE, ZT_ADD, ZT_REPLACE };
enum { ZTT_U8, ZTT_U16, ZTT_U24 };
// Texcoord offsets of the draw's primitive (GXEnableTexOffsets): across a point or across a line's width.
enum { TCO_NONE, TCO_POINT, TCO_LINE };
// The RSX texcoord the point sprite coordinate replaces (rsxdev point sprites).
#define FIN_SPRITE (FIN_TC0 + 9)

enum { TO_ADD, TO_SUB, TO_GT, TO_EQ };
// What a compare compares, in place of the scale: red, green and red, blue, green and red as one number, or each
// channel by itself. The first three use the colour inputs for the alpha too.
enum { TW_R8, TW_GR16, TW_BGR24, TW_EACH };
// Indirect offsets, GX_ITF_*, and wraps, GX_ITW_*.
enum { ITF_8, ITF_5, ITF_4, ITF_3 };
enum { ITW_OFF, ITW_256, ITW_128, ITW_64, ITW_32, ITW_16, ITW_0 };

typedef struct TevComb {
    u8 a, b, c, d, op, bias, scale, clamp, dest; // op: TO_*; scale: TS_*, or TW_*; dest: PREV, REG0, REG1, REG2
} TevComb;

typedef struct TevStage {
    TevComb col, alp;
    s8 tex;      // texture unit, -1 = none
    u8 texcoord; // texcoord set of the lookup
    u8 proj;     // texcoord is projective (s, t, 0, q)
    u8 ras;      // RAS_*
    u8 ras_swap[4], tex_swap[4]; // source component of r, g, b, a
    u8 kcsel, kasel;             // GX_TEV_KCSEL_*, GX_TEV_KASEL_*
    u8 ind;                      // 1 + the indirect stage, 0 = the texcoord as it is
    u8 ind_fmt, ind_bias;        // ITF_*; the bias on s, t, u: bits 0-2
    u8 ind_mtx;                  // 1 + the matrix, 0 = no offset
    u8 ind_wrap[2];              // ITW_* of s and t
    u8 ind_prev;                 // adds the coordinates of the stage before
    float ind_size[2];           // the texcoord's size in texels (SU_SSIZE)
    float ind_inv[2];            // 1 / the texture's size
} TevStage;

typedef struct TevIndirect {
    u8 tex, texcoord, proj;
    float scale[2]; // texcoord to normalized coordinates
} TevIndirect;

// Cached by its bytes: clear it with memset before filling it. An input id below 0 means the value is in the
// code (kval, reg, fog_param, fog_color), used when the RSX has no free interpolant for it.
typedef struct TevConfig {
    u8 nstages;
    u8 fog;       // FOG_*
    u8 fog_ortho; // orthographic projection
    s8 kin[4];    // FP input of K0-K3, as (r, g, b, a)
    s8 rin[4];    // FP input of the start value of PREV, REG0, REG1, REG2
    s8 fog_pin;   // FP input of (A * 2^24, B magnitude, 2^-B shift, C), or of (A / 2^24, 0, 0, C) when orthographic
    s8 fog_cin;   // FP input of the fog colour
    u8 fog_ratio; // FOG_RATIO: fog_pin is (n, d) from the vertex program, n / d the fog before its curve: no use of the depth.
                  // FOG_UNIT: fog_pin is FIN_FOGC, whose y has the curve
    s8 min[3][2]; // FP input of the rows of each indirect matrix, in texels
    u8 ztex_op;   // ZT_*
    u8 ztex_type; // ZTT_*
    u8 early_depth; // BP 0x43 bit 6: z textures affect fog, but not the depth buffer
    u8 tco_kind;  // TCO_*
    u8 tco_mask;  // texcoords that take the offset
    // GX's constant destination alpha: the output alpha is dst_pass where the alpha test (dst_func, a GX compare,
    // against dst_ref) passes, dst_fail elsewhere.
    u8 dst_on, dst_func, dst_ref;
    u8 dst_mul; // and the colour is multiplied by the alpha it had, in place of the blend's source factor
    u8 drop_zero; // no pixel whose red, green and blue are together below so many 255ths, less a half; 0: all (FpProg)
    TevStage st[16];
    TevIndirect ind[4];
    float mval[3][2][4];
    float kval[4][4];
    float reg[4][4];
    float fog_param[4];
    float fog_color[4];
    float ztex_bias; // 24-bit
    float tco;       // the offset, in texture widths
    float dst_pass, dst_fail;
} TevConfig;

// The TEV registers a config reads before any stage writes them: bit r for PREV, REG0, REG1, REG2.
u32 tev_regs_read(const TevConfig* cfg);
// The konst colours it reads: bit n for Kn.
u32 tev_konst_read(const TevConfig* cfg);
// Whether the program's alpha is 1 at every pixel, from the konst colours and the registers' start alphas the draw has
// and the alpha of each colour channel, or TEV_VARIES. "false" also where it cannot tell: textures count as varying.
#define TEV_VARIES (-1e9f)
bool tev_alpha_one(const TevConfig* cfg, const float konst[4][4], const float reg[4], const float ras[2],
                   u32 tex_opaque);
// Whether it is 0 at every pixel where the textures of tex_clear have an alpha of 0.
bool tev_alpha_zero(const TevConfig* cfg, const float konst[4][4], const float reg[4], const float ras[2], u32 tex_opaque,
                    u32 tex_clear);
// Whether tev_gen writes the shortest form of each stage (at first), or all stages alike.
void tev_set_simplify(bool on);
// Builds the fragment program; returns its slot count, or -1.
int tev_gen(const TevConfig* cfg, FpProg* p);
// CPU reference for one pixel: ras[2] = vertex colours, tex[unit] = the texel each unit returns, depth = window
// z in 0..1. kval, reg and the fog values are always taken from the config here.
void tev_ref(const TevConfig* cfg, const float ras[2][4], const float tex[8][4], float depth, float out[4]);

// EFB copy colour matrix: out = round(t * mask) / mask * M + add (colmat[28], as Dolphin's TextureCacheBase).
// depth: t is the Z24S8 depth buffer read as A8R8G8B8, taken as (Z high, Z mid, Z low, 1) as Dolphin does.
int copy_gen(const float colmat[28], bool depth, FpProg* p);
// The texel as it is, from texcoord 0 on unit 0.
int plain_gen(FpProg* p);

#endif
