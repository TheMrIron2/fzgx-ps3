// Copyright 2026 Dolphin Emulator Project
// Licensed under GPLv2+; refer to the license.txt file included.

#include "tevgen.h"

#include <math.h>
#include <string.h>

// RSX temps: R1 PREV, R2-R4 REG0-REG2, R5 the stage's texel, R6-R8 inputs a b c, R9 input d, R10-R11 fog,
// R12 the z texture's depth, R13 an offset texcoord, R14 the indirect texel as bytes. R0 is the output.
// R10 and R11 also hold a compare's result and a stage's indirect offset.
enum {
    RT_TEX = 5, RT_A = 6, RT_B = 7, RT_C = 8, RT_D = 9, RT_F = 10, RT_G = 11, RT_Z = 12, RT_TC = 13, RT_IND = 14
};

typedef struct Operand {
    bool is_const;
    FpSrc s;    // when not constant
    float v[4]; // when constant: only the lanes the combiner uses matter
} Operand;

static const float k_bias[3] = { 0.0f, 0.5f, -0.5f };
static const float k_scale[4] = { 1.0f, 2.0f, 4.0f, 0.5f };
// KCSEL/KASEL 0x00-0x07: fixed fractions, as Dolphin's PixelShaderGen tables.
static const int k_fixed[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };

static FpSrc swizzled(FpSrc s, const u8 swap[4])
{
    int i;

    for (i = 0; i < 4; i++) {
        s.swz[i] = swap[i];
    }
    return s;
}

// One source component in all lanes.
static FpSrc replicated(FpSrc s, u8 component)
{
    int i;

    for (i = 0; i < 4; i++) {
        s.swz[i] = component;
    }
    return s;
}

static Operand constant(float x, float y, float z, float w)
{
    Operand o;

    memset(&o, 0, sizeof(o));
    o.is_const = true;
    o.v[0] = x;
    o.v[1] = y;
    o.v[2] = z;
    o.v[3] = w;
    return o;
}

static Operand source(FpSrc s)
{
    Operand o;

    memset(&o, 0, sizeof(o));
    o.s = s;
    return o;
}

static FpSrc ras(const TevStage* st)
{
    return fp_in(st->ras == RAS_COL1 ? FIN_COL1 : FIN_COL0, NULL);
}

static Operand konst_color(const TevConfig* cfg, const TevStage* st)
{
    int sel = st->kcsel, n, comp;

    if (sel < 8) {
        float f = k_fixed[sel] / 255.0f;
        return constant(f, f, f, 0.0f);
    }
    if (sel < 0x0C) {
        return constant(0.0f, 0.0f, 0.0f, 0.0f);
    }
    if (sel < 0x10) {
        n = sel - 0x0C;
        if (cfg->kin[n] >= 0) {
            return source(fp_in(cfg->kin[n], NULL));
        }
        return constant(cfg->kval[n][0], cfg->kval[n][1], cfg->kval[n][2], 0.0f);
    }
    // 0x10-0x1F: one channel of K0-K3 in all lanes (r, g, b, a in groups of four).
    n = sel & 3;
    comp = (sel - 0x10) >> 2;
    if (cfg->kin[n] >= 0) {
        return source(replicated(fp_in(cfg->kin[n], NULL), (u8) comp));
    }
    return constant(cfg->kval[n][comp], cfg->kval[n][comp], cfg->kval[n][comp], 0.0f);
}

static Operand konst_alpha(const TevConfig* cfg, const TevStage* st)
{
    int sel = st->kasel, n, comp;

    if (sel < 8) {
        return constant(0.0f, 0.0f, 0.0f, k_fixed[sel] / 255.0f);
    }
    if (sel < 0x10) {
        return constant(0.0f, 0.0f, 0.0f, 0.0f);
    }
    n = sel & 3;
    comp = (sel - 0x10) >> 2;
    if (cfg->kin[n] >= 0) {
        return source(replicated(fp_in(cfg->kin[n], NULL), (u8) comp));
    }
    return constant(0.0f, 0.0f, 0.0f, cfg->kval[n][comp]);
}

static Operand color_in(const TevConfig* cfg, const TevStage* st, int sel)
{
    switch (sel) {
    case CC_CPREV:
        return source(fp_t(1, NULL));
    case CC_APREV:
        return source(fp_t(1, "w"));
    case CC_C0:
        return source(fp_t(2, NULL));
    case CC_A0:
        return source(fp_t(2, "w"));
    case CC_C1:
        return source(fp_t(3, NULL));
    case CC_A1:
        return source(fp_t(3, "w"));
    case CC_C2:
        return source(fp_t(4, NULL));
    case CC_A2:
        return source(fp_t(4, "w"));
    // A stage without a texture reads white, as Dolphin's TEV.
    case CC_TEXC:
        return st->tex < 0 ? constant(1, 1, 1, 1) : source(swizzled(fp_t(RT_TEX, NULL), st->tex_swap));
    case CC_TEXA:
        return st->tex < 0 ? constant(1, 1, 1, 1) : source(replicated(fp_t(RT_TEX, NULL), st->tex_swap[3]));
    case CC_RASC:
        return st->ras == RAS_ZERO ? constant(0, 0, 0, 0) : source(swizzled(ras(st), st->ras_swap));
    case CC_RASA:
        return st->ras == RAS_ZERO ? constant(0, 0, 0, 0) : source(replicated(ras(st), st->ras_swap[3]));
    case CC_ONE:
        return constant(1, 1, 1, 0);
    case CC_HALF:
        return constant(0.5f, 0.5f, 0.5f, 0);
    case CC_KONST:
        return konst_color(cfg, st);
    default:
        return constant(0, 0, 0, 0);
    }
}

static Operand alpha_in(const TevConfig* cfg, const TevStage* st, int sel)
{
    switch (sel) {
    case CA_APREV:
        return source(fp_t(1, "w"));
    case CA_A0:
        return source(fp_t(2, "w"));
    case CA_A1:
        return source(fp_t(3, "w"));
    case CA_A2:
        return source(fp_t(4, "w"));
    case CA_TEXA:
        return st->tex < 0 ? constant(1, 1, 1, 1) : source(replicated(fp_t(RT_TEX, NULL), st->tex_swap[3]));
    case CA_RASA:
        return st->ras == RAS_ZERO ? constant(0, 0, 0, 0) : source(replicated(ras(st), st->ras_swap[3]));
    case CA_KONST:
        return konst_alpha(cfg, st);
    default:
        return constant(0, 0, 0, 0);
    }
}

// Loads the colour operand into dst.xyz and the alpha operand into dst.w, in one MOV when they can share it.
static void load_operand(FpProg* p, int dst, Operand c, Operand a, bool sat)
{
    FpSrc z = fp_t(0, NULL);

    if (c.is_const && a.is_const) {
        int k = fp_const(p, c.v[0], c.v[1], c.v[2], a.v[3]);
        fp_op(p, FOP_MOV, dst, 0xF, false, fp_c(k, NULL), z, z);
        return;
    }
    if (!c.is_const && !a.is_const && c.s.type == a.s.type && c.s.index == a.s.index) {
        FpSrc s = c.s;

        s.swz[3] = a.s.swz[3];
        fp_op(p, FOP_MOV, dst, 0xF, sat, s, z, z);
        return;
    }
    if (c.is_const) {
        fp_op(p, FOP_MOV, dst, 0x7, false, fp_c(fp_const(p, c.v[0], c.v[1], c.v[2], 0.0f), NULL), z, z);
    } else {
        fp_op(p, FOP_MOV, dst, 0x7, sat, c.s, z, z);
    }
    if (a.is_const) {
        fp_op(p, FOP_MOV, dst, 0x8, false, fp_c(fp_const(p, 0.0f, 0.0f, 0.0f, a.v[3]), NULL), z, z);
    } else {
        fp_op(p, FOP_MOV, dst, 0x8, sat, a.s, z, z);
    }
}

static bool comb_same(const TevComb* x, const TevComb* y)
{
    return x->op == y->op && x->bias == y->bias && x->scale == y->scale && x->clamp == y->clamp;
}

// ---- Simplified stages, from Dusklight PS3 --------------------------------------------------------------------------
// A stage is d +- ((1 - c) * a + c * b), with a bias, a scale and a clamp. Written out in full that is four loads, two
// adds, a multiply-add and a copy; most stages have zeros and ones in it ("texture times light" is one multiply).
// Each stage, or its colour and its alpha apart, takes the shortest form its operands allow. Of the compares, those of stage_compare do.
static bool simplify = true;

void tev_set_simplify(bool on)
{
    simplify = on;
}

typedef struct Gen {
    FpProg* p;
    bool ranged[4][2]; // PREV, REG0-2: colour and alpha known to be within 0..1
    s8 input[4][2];    // the interpolant their start value still comes from, -1: written since
} Gen;

static bool lanes_are(const Operand* o, int mask, float v)
{
    int i;

    if (!o->is_const) {
        return false;
    }
    for (i = 0; i < 4; i++) {
        if (((mask >> i) & 1) && o->v[i] != v) {
            return false;
        }
    }
    return true;
}

static bool same_operand(const Operand* x, const Operand* y, int mask)
{
    int i;

    if (x->is_const != y->is_const) {
        return false;
    }
    if (!x->is_const && (x->s.type != y->s.type || x->s.index != y->s.index || x->s.neg != y->s.neg)) {
        return false;
    }
    for (i = 0; i < 4; i++) {
        if (((mask >> i) & 1) && (x->is_const ? x->v[i] != y->v[i] : x->s.swz[i] != y->s.swz[i])) {
            return false;
        }
    }
    return true;
}

// Lane i of x where bit i of mask is set, of y elsewhere. False when one source cannot give both.
static bool join(const Operand* x, const Operand* y, int mask, Operand* out)
{
    int i;

    if (x->is_const != y->is_const ||
        (!x->is_const && (x->s.type != y->s.type || x->s.index != y->s.index || x->s.neg != y->s.neg))) {
        return false;
    }
    *out = *x;
    for (i = 0; i < 4; i++) {
        if (!((mask >> i) & 1)) {
            out->v[i] = y->v[i];
            out->s.swz[i] = y->s.swz[i];
        }
    }
    return true;
}

static FpSrc src_of(Gen* g, const Operand* o, int mask)
{
    float v[4];
    int i, last = 0;

    if (!o->is_const) {
        return o->s;
    }
    // The lanes not written repeat one that is, so equal constants are found equal.
    for (i = 0; i < 4; i++) {
        last = ((mask >> i) & 1) ? i : last;
    }
    for (i = 0; i < 4; i++) {
        v[i] = o->v[((mask >> i) & 1) ? i : last];
    }
    return fp_c(fp_const(g->p, v[0], v[1], v[2], v[3]), NULL);
}

// fp_op within the RSX's rules: one constant and one interpolated input an instruction. Others go through a temp.
static void op3(Gen* g, int op, int dst, int mask, bool sat, int n, FpSrc a, FpSrc b, FpSrc c)
{
    static const int temps[3] = { RT_A, RT_C, RT_D };
    FpSrc s[3] = { a, b, c }, z = fp_t(0, NULL);
    int konst = -1, input = -1, i;

    for (i = 0; i < n; i++) {
        int* seen = s[i].type == FS_CONST ? &konst : s[i].type == FS_INPUT ? &input : NULL;

        if (seen == NULL) {
            continue;
        }
        if (*seen >= 0 && *seen != s[i].index) {
            FpSrc t = s[i];

            fp_op(g->p, FOP_MOV, temps[i], 0xF, false, t, z, z);
            s[i] = fp_t(temps[i], NULL);
        } else {
            *seen = s[i].index;
        }
    }
    fp_op(g->p, op, dst, mask, sat, s[0], n > 1 ? s[1] : z, n > 2 ? s[2] : z);
}

// Whether the operand can lie outside 0..1 (a TEV register an unclamped stage wrote, or that came in).
static bool in_unit(const Gen* g, const Operand* o, int mask)
{
    int i;

    if (o->is_const || o->s.type == FS_INPUT || o->s.index == RT_TEX) {
        return true;
    }
    if (o->s.index >= 1 && o->s.index <= 4) {
        for (i = 0; i < 4; i++) {
            if (((mask >> i) & 1) && !g->ranged[o->s.index - 1][o->s.swz[i] == 3]) {
                return false;
            }
        }
        return true;
    }
    return false;
}

// The interpolant an operand comes straight from, -1: none.
static int input_of(const Gen* g, const Operand* o, int mask)
{
    int i, at = -1;

    if (o->is_const) {
        return -1;
    }
    if (o->s.type == FS_INPUT) {
        return o->s.index;
    }
    if (o->s.index < 1 || o->s.index > 4) {
        return -1;
    }
    for (i = 0; i < 4; i++) {
        if ((mask >> i) & 1) {
            at = g->input[o->s.index - 1][o->s.swz[i] == 3];
            if (at < 0) {
                return -1;
            }
        }
    }
    return at;
}

// One combiner over the lanes of mask into register dst.
static void combine(Gen* g, const TevComb* cb, int dst, int mask, Operand a, Operand b, Operand c, Operand d)
{
    static const int clamp_temps[3] = { RT_F, RT_G, RT_Z };
    Operand* abc[3] = { &a, &b, &c };
    Operand zero = constant(0, 0, 0, 0);
    bool simple = cb->bias == TB_ZERO && cb->scale == TS_1, sat = simple && cb->clamp, neg = cb->op != 0;
    bool d0 = lanes_are(&d, mask, 0.0f), unit = false;
    int out = simple ? dst : RT_B, i, k;
    FpSrc z = fp_t(0, NULL), sa, sb, sc, sd, r;

    // 8-bit operands: a, b and c clamp.
    for (i = 0; i < 3; i++) {
        if (!in_unit(g, abc[i], mask)) {
            fp_op(g->p, FOP_MOV, clamp_temps[i], mask, true, abc[i]->s, z, z);
            *abc[i] = source(fp_t(clamp_temps[i], NULL));
        }
    }
    if (lanes_are(&c, mask, 0.0f) || same_operand(&a, &b, mask)) {
        b = zero;
        c = zero;
    } else if (lanes_are(&c, mask, 1.0f)) {
        a = b;
        b = zero;
        c = zero;
    }
    // All constant: one constant.
    if (a.is_const && b.is_const && c.is_const) {
        for (i = 0; i < 4; i++) {
            a.v[i] = (1.0f - c.v[i]) * a.v[i] + c.v[i] * b.v[i];
        }
        b = zero;
        c = zero;
    }
    sd = src_of(g, &d, mask);
    if (lanes_are(&c, mask, 0.0f)) {
        // d +- a
        sa = src_of(g, &a, mask);
        if (lanes_are(&a, mask, 0.0f)) {
            unit = d.is_const || in_unit(g, &d, mask);
            if (out != dst || d.is_const || d.s.type != FS_TEMP || d.s.index != dst || (sat && !unit) ||
                !same_operand(&d, &(Operand) { .s = fp_t(dst, NULL) }, mask)) {
                fp_op(g->p, FOP_MOV, out, mask, sat && !unit, sd, z, z);
            }
        } else if (d0) {
            unit = !neg;
            fp_op(g->p, FOP_MOV, out, mask, sat && neg, neg ? fp_neg(sa) : sa, z, z);
        } else if (d.is_const && a.is_const) {
            for (i = 0; i < 4; i++) {
                a.v[i] = d.v[i] + (neg ? -a.v[i] : a.v[i]);
            }
            fp_op(g->p, FOP_MOV, out, mask, sat, src_of(g, &a, mask), z, z);
        } else {
            op3(g, FOP_ADD, out, mask, sat, 2, sd, neg ? fp_neg(sa) : sa, z);
        }
    } else if (lanes_are(&a, mask, 0.0f)) {
        // d +- b * c
        if (lanes_are(&b, mask, 1.0f)) {
            b = c;
            sb = src_of(g, &b, mask);
            if (d0) {
                unit = !neg;
                fp_op(g->p, FOP_MOV, out, mask, sat && neg, neg ? fp_neg(sb) : sb, z, z);
            } else {
                op3(g, FOP_ADD, out, mask, sat, 2, sd, neg ? fp_neg(sb) : sb, z);
            }
        } else {
            sb = src_of(g, &b, mask);
            sc = src_of(g, &c, mask);
            sb = neg ? fp_neg(sb) : sb;
            if (d0) {
                unit = !neg;
                op3(g, FOP_MUL, out, mask, sat && neg, 2, sb, sc, z);
            } else {
                op3(g, FOP_MAD, out, mask, sat, 3, sb, sc, sd);
            }
        }
    } else if (lanes_are(&b, mask, 0.0f) && lanes_are(&a, mask, 1.0f) && d.is_const) {
        // d +- (1 - c)
        for (i = 0; i < 4; i++) {
            d.v[i] += neg ? -1.0f : 1.0f;
        }
        sc = src_of(g, &c, mask);
        op3(g, FOP_ADD, out, mask, sat && !(d0 && !neg), 2, src_of(g, &d, mask), neg ? sc : fp_neg(sc), z);
        unit = d0 && !neg;
    } else {
        // a + c * (b - a); without b, a - c * a.
        bool nob = lanes_are(&b, mask, 0.0f);
        int t = d0 ? out : RT_B;

        sa = src_of(g, &a, mask);
        sc = src_of(g, &c, mask);
        if (!nob && !neg && input_of(g, &a, mask) >= 0 && input_of(g, &b, mask) >= 0 && input_of(g, &c, mask) < 0 &&
            !c.is_const && input_of(g, &a, mask) != input_of(g, &b, mask)) {
            // Both ends on interpolants, one of which an instruction can read: (a - c * a) + c * b (+ d).
            fp_op(g->p, FOP_MAD, RT_B, mask, false, fp_neg(sa), sc, sa);
            if (d0) {
                unit = true;
                fp_op(g->p, FOP_MAD, out, mask, false, src_of(g, &b, mask), sc, fp_t(RT_B, NULL));
            } else {
                fp_op(g->p, FOP_MAD, RT_B, mask, false, src_of(g, &b, mask), sc, fp_t(RT_B, NULL));
                op3(g, FOP_ADD, out, mask, sat, 2, sd, fp_t(RT_B, NULL), z);
            }
            goto scale;
        }
        if (nob) {
            r = fp_neg(sa);
        } else {
            op3(g, FOP_ADD, RT_B, mask, false, 2, src_of(g, &b, mask), fp_neg(sa), z);
            r = fp_t(RT_B, NULL);
        }
        if (d0) {
            unit = !neg;
            op3(g, FOP_MAD, t, mask, sat && neg, 3, neg ? fp_neg(r) : r, sc, neg ? fp_neg(sa) : sa);
        } else {
            op3(g, FOP_MAD, t, mask, false, 3, r, sc, sa);
            r = fp_t(RT_B, NULL);
            fp_op(g->p, FOP_ADD, out, mask, sat, sd, neg ? fp_neg(r) : r, z);
        }
    }
scale:
    if (!simple) {
        float m = k_scale[cb->scale];

        if (cb->bias == TB_ZERO && fp_scale_last(g->p, RT_B, dst, mask, m, cb->clamp != 0)) {
            unit = unit && m <= 1.0f;
            goto done;
        }
        k = fp_const(g->p, m, k_bias[cb->bias] * m, 0.0f, 0.0f);
        r = fp_t(RT_B, NULL);
        if (cb->bias == TB_ZERO) {
            fp_op(g->p, FOP_MUL, dst, mask, cb->clamp != 0, r, fp_c(k, "x"), z);
        } else {
            fp_op(g->p, FOP_MAD, dst, mask, cb->clamp != 0, r, fp_c(k, "x"), fp_c(k, "y"));
        }
        unit = unit && cb->bias == TB_ZERO && m <= 1.0f;
    }
done:
    unit = unit || cb->clamp;
    if (mask & 7) {
        g->ranged[dst - 1][0] = unit;
        g->input[dst - 1][0] = -1;
    }
    if (mask & 8) {
        g->ranged[dst - 1][1] = unit;
        g->input[dst - 1][1] = -1;
    }
}

static void stage_simple(Gen* g, const TevConfig* cfg, const TevStage* st)
{
    Operand c[4] = { color_in(cfg, st, st->col.a), color_in(cfg, st, st->col.b), color_in(cfg, st, st->col.c),
                     color_in(cfg, st, st->col.d) };
    Operand a[4] = { alpha_in(cfg, st, st->alp.a), alpha_in(cfg, st, st->alp.b), alpha_in(cfg, st, st->alp.c),
                     alpha_in(cfg, st, st->alp.d) };
    Operand j[4];
    bool one = st->col.dest == st->alp.dest && comb_same(&st->col, &st->alp);
    int i;

    for (i = 0; i < 4 && one; i++) {
        one = join(&c[i], &a[i], 7, &j[i]);
    }
    if (one) {
        combine(g, &st->col, 1 + st->col.dest, 0xF, j[0], j[1], j[2], j[3]);
        return;
    }
    // The colour reads alphas, the alpha no colours: colour first, each into its own lanes.
    combine(g, &st->col, 1 + st->col.dest, 0x7, c[0], c[1], c[2], c[3]);
    combine(g, &st->alp, 1 + st->alp.dest, 0x8, a[0], a[1], a[2], a[3]);
}

// An operand of a compare on the lanes of mask, clamped, in whole bytes: in dst, or a constant.
static FpSrc whole_bytes(Gen* g, Operand o, int mask, int dst)
{
    FpSrc z = fp_t(0, NULL);
    int k, i;

    if (o.is_const) {
        for (i = 0; i < 4; i++) {
            o.v[i] = floorf((o.v[i] < 0.0f ? 0.0f : o.v[i] > 1.0f ? 1.0f : o.v[i]) * 255.0f + 0.5f);
        }
        return src_of(g, &o, mask);
    }
    if (!in_unit(g, &o, mask)) {
        fp_op(g->p, FOP_MOV, dst, mask, true, o.s, z, z);
        o.s = fp_t(dst, NULL);
    }
    k = fp_const(g->p, 255.0f, 0.5f, 0.0f, 0.0f);
    fp_op(g->p, FOP_MAD, dst, mask, false, o.s, fp_c(k, "x"), fp_c(k, "y"));
    fp_op(g->p, FOP_FLR, dst, mask, false, fp_t(dst, NULL), z, z);
    return fp_t(dst, NULL);
}

// d + c where a is greater than b, else d: of the red channels, or of each channel. False for the other compares.
static bool stage_compare(Gen* g, const TevConfig* cfg, const TevStage* st)
{
    const TevComb* cb[2] = { &st->col, &st->alp };
    const Operand a = color_in(cfg, st, st->col.a), b = color_in(cfg, st, st->col.b);
    FpSrc z = fp_t(0, NULL), f, s, t;
    bool red = false;
    int i;

    for (i = 0; i < 2; i++) {
        if (cb[i]->op == TO_EQ || (cb[i]->op == TO_GT && cb[i]->scale != TW_R8 && cb[i]->scale != TW_EACH)) {
            return false;
        }
        red = red || (cb[i]->op == TO_GT && cb[i]->scale == TW_R8);
    }
    // All results into RT_F, before the colour is written: the alpha may compare the colour's inputs.
    if (red) {
        if (same_operand(&a, &b, 0) && !a.is_const && in_unit(g, &a, 1) && in_unit(g, &b, 1)) {
            Operand both = a;

            // One register has both.
            both.s.swz[1] = b.s.swz[0];
            s = whole_bytes(g, both, 3, RT_G);
            t = replicated(s, 1);
        } else {
            Operand y = b;

            for (i = 1; i < 4; i++) {
                y.s.swz[i] = y.s.swz[0];
                y.v[i] = y.v[0];
            }
            s = whole_bytes(g, a, 1, RT_G);
            t = whole_bytes(g, y, 2, RT_G);
            t = replicated(t, t.type == FS_CONST ? 0 : 1);
        }
        s = replicated(s, 0);
        if (s.type == FS_CONST && t.type == FS_CONST) {
            fp_op(g->p, FOP_MOV, RT_G, 1, false, s, z, z);
            s = fp_t(RT_G, "x");
        }
    }
    for (i = 0; i < 2; i++) {
        const int mask = i == 0 ? 7 : 8;

        if (cb[i]->op != TO_GT) {
            continue;
        }
        if (cb[i]->scale == TW_R8) {
            fp_op(g->p, FOP_SLT, RT_F, i == 0 ? 1 : 8, false, t, s, z);
        } else {
            FpSrc x = whole_bytes(g, i == 0 ? a : alpha_in(cfg, st, st->alp.a), mask, RT_F);
            FpSrc y = whole_bytes(g, i == 0 ? b : alpha_in(cfg, st, st->alp.b), mask, i == 0 && red ? RT_Z : RT_G);

            if (x.type == FS_CONST && y.type == FS_CONST) {
                fp_op(g->p, FOP_MOV, RT_F, mask, false, x, z, z);
                x = fp_t(RT_F, NULL);
            }
            fp_op(g->p, FOP_SLT, RT_F, mask, false, y, x, z);
        }
    }
    for (i = 0; i < 2; i++) {
        const int mask = i == 0 ? 7 : 8, dst = 1 + cb[i]->dest;
        Operand c = i == 0 ? color_in(cfg, st, st->col.c) : alpha_in(cfg, st, st->alp.c);
        Operand d = i == 0 ? color_in(cfg, st, st->col.d) : alpha_in(cfg, st, st->alp.d);

        if (cb[i]->op != TO_GT) {
            combine(g, cb[i], dst, mask, i == 0 ? a : alpha_in(cfg, st, st->alp.a),
                    i == 0 ? b : alpha_in(cfg, st, st->alp.b), c, d);
            continue;
        }
        f = cb[i]->scale == TW_EACH ? fp_t(RT_F, NULL) : fp_t(RT_F, i == 0 ? "x" : "w");
        if (!in_unit(g, &c, mask)) {
            fp_op(g->p, FOP_MOV, RT_C, mask, true, c.s, z, z);
            c = source(fp_t(RT_C, NULL));
        }
        if (lanes_are(&d, mask, 0.0f)) {
            op3(g, FOP_MUL, dst, mask, false, 2, f, src_of(g, &c, mask), z);
        } else {
            op3(g, FOP_MAD, dst, mask, cb[i]->clamp != 0, 3, f, src_of(g, &c, mask), src_of(g, &d, mask));
        }
        g->ranged[cb[i]->dest][i] = cb[i]->clamp != 0 || lanes_are(&d, mask, 0.0f);
        g->input[cb[i]->dest][i] = -1;
    }
    return true;
}

// The results of the stage's compares, 1 or 0, into RT_F: the colour's in xyz, the alpha's in w.
static void gen_compares(FpProg* p, const TevStage* st)
{
    static const float weights[3][3] = { { 1, 0, 0 }, { 1, 256, 0 }, { 1, 256, 65536 } };
    FpSrc z = fp_t(0, NULL), f = fp_t(RT_F, NULL), g = fp_t(RT_G, NULL);
    const TevComb* cb[2] = { &st->col, &st->alp };
    int k = fp_const(p, 255.0f, 0.5f, -0.5f, 0.0f), i;

    // a - b in whole bytes: the weighted sum of the differences is then exact in float.
    fp_op(p, FOP_MAD, RT_F, 0xF, false, fp_t(RT_A, NULL), fp_c(k, "x"), fp_c(k, "y"));
    fp_op(p, FOP_FLR, RT_F, 0xF, false, f, z, z);
    fp_op(p, FOP_MAD, RT_G, 0xF, false, fp_t(RT_B, NULL), fp_c(k, "x"), fp_c(k, "y"));
    fp_op(p, FOP_FLR, RT_G, 0xF, false, g, z, z);
    fp_op(p, FOP_ADD, RT_G, 0xF, false, f, fp_neg(g), z);
    for (i = 0; i < 2; i++) {
        int mask = i == 0 ? 0x7 : 0x8;
        FpSrc d = g;

        if (cb[i]->op < TO_GT) {
            continue;
        }
        if (cb[i]->scale != TW_EACH) {
            const float* w = weights[cb[i]->scale];

            fp_op(p, FOP_DP3, RT_F, mask, false, g, fp_c(fp_const(p, w[0], w[1], w[2], 0.0f), NULL), z);
            d = f;
        }
        if (cb[i]->op == TO_GT) {
            fp_op(p, FOP_SGE, RT_F, mask, false, d, fp_c(k, "y"), z);
        } else {
            fp_op(p, FOP_MUL, RT_F, mask, false, d, d, z);
            fp_op(p, FOP_SLT, RT_F, mask, false, f, fp_c(k, "y"), z);
        }
    }
}

// r = (d +- r + bias) * scale on the lanes of mask, saturated when clamped. r is in RT_B on entry. A compare is
// d + c where RT_F has 1.
static void finish(FpProg* p, const TevComb* cb, int mask)
{
    FpSrc z = fp_t(0, NULL), r = fp_t(RT_B, NULL);
    bool simple = cb->bias == TB_ZERO && cb->scale == TS_1;

    if (cb->op >= TO_GT) {
        fp_op(p, FOP_MAD, RT_B, mask, cb->clamp != 0, fp_t(RT_F, NULL), fp_t(RT_C, NULL), fp_t(RT_D, NULL));
        return;
    }

    fp_op(p, FOP_ADD, RT_B, mask, simple && cb->clamp, fp_t(RT_D, NULL), cb->op ? fp_neg(r) : r, z);
    if (!simple) {
        float s = k_scale[cb->scale];
        int k = fp_const(p, s, k_bias[cb->bias] * s, 0.0f, 0.0f);

        fp_op(p, FOP_MAD, RT_B, mask, cb->clamp != 0, r, fp_c(k, "x"), fp_c(k, "y"));
    }
}

u32 tev_regs_read(const TevConfig* cfg)
{
    u32 written_c = 0, written_a = 0, read = 0;
    int i, k;

    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];
        const u8 csel[4] = { st->col.a, st->col.b, st->col.c, st->col.d };
        const u8 asel[4] = { st->alp.a, st->alp.b, st->alp.c, st->alp.d };

        for (k = 0; k < 4; k++) {
            if (csel[k] <= CC_A2) {
                u32 r = csel[k] >> 1;
                bool alpha = csel[k] & 1;

                if (!((alpha ? written_a : written_c) & (1u << r))) {
                    read |= 1u << r;
                }
            }
            if (asel[k] <= CA_A2 && !(written_a & (1u << asel[k]))) {
                read |= 1u << asel[k];
            }
        }
        written_c |= 1u << st->col.dest;
        written_a |= 1u << st->alp.dest;
    }
    // The output is PREV.
    if (!(written_c & written_a & 1)) {
        read |= 1;
    }
    return read;
}

u32 tev_konst_read(const TevConfig* cfg)
{
    u32 read = 0;
    int i;

    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];
        const u8 csel[4] = { st->col.a, st->col.b, st->col.c, st->col.d };
        const u8 asel[4] = { st->alp.a, st->alp.b, st->alp.c, st->alp.d };
        int k;

        for (k = 0; k < 4; k++) {
            if (csel[k] == CC_KONST && st->kcsel >= 0x0C) {
                read |= 1u << (st->kcsel < 0x10 ? st->kcsel - 0x0C : st->kcsel & 3);
            }
            if (asel[k] == CA_KONST && st->kasel >= 0x10) {
                read |= 1u << (st->kasel & 3);
            }
        }
    }
    return read;
}

// The fog factor into R10.x, then PREV.rgb toward the fog colour. As Dolphin's PixelShaderGen, in float.
// depth: the window depth in 0..1.
static void gen_fog(const TevConfig* cfg, FpProg* p, FpSrc depth)
{
    FpSrc z = fp_t(0, NULL), f = fp_t(RT_F, "x"), prm = z, col, c = fp_t(1, NULL);
    bool rev = cfg->fog == FOG_REV_EXP || cfg->fog == FOG_REV_EXP2;
    bool sq = cfg->fog == FOG_EXP2 || cfg->fog == FOG_REV_EXP2;

    if (cfg->fog_pin >= 0) {
        prm = fp_in(cfg->fog_pin, NULL);
    } else {
        prm = fp_c(fp_const(p, cfg->fog_param[0], cfg->fog_param[1], cfg->fog_param[2], cfg->fog_param[3]), NULL);
    }
    if (cfg->fog_cin >= 0) {
        col = fp_in(cfg->fog_cin, NULL);
    } else {
        col = fp_c(fp_const(p, cfg->fog_color[0], cfg->fog_color[1], cfg->fog_color[2], 0.0f), NULL);
    }
    // zs: the window depth as a 24-bit value.
    if (!cfg->fog_ratio) {
        fp_op(p, FOP_MUL, RT_F, 1, false, depth, fp_c(fp_const(p, 16777216.0f, 0.0f, 0.0f, 0.0f), "x"), z);
    }
    if (cfg->fog_ratio == FOG_UNIT) {
        fp_op(p, FOP_MOV, RT_F, 1, false, fp_in(FIN_FOGC, "yyyy"), z, z);
    } else if (cfg->fog_ratio) {
        fp_op(p, FOP_RCP, RT_F, 1, false, fp_in(cfg->fog_pin, "yyyy"), z, z);
        fp_op(p, FOP_MUL, RT_F, 1, true, f, fp_in(cfg->fog_pin, "xxxx"), z);
    } else if (cfg->fog_ortho) {
        fp_op(p, FOP_MAD, RT_F, 1, true, f, replicated(prm, 0), fp_neg(replicated(prm, 3)));
    } else {
        // ze = A / (B - zs >> shift) - C
        fp_op(p, FOP_MAD, RT_F, 2, false, fp_neg(f), replicated(prm, 2), replicated(prm, 1));
        fp_op(p, FOP_RCP, RT_F, 2, false, fp_t(RT_F, "y"), z, z);
        fp_op(p, FOP_MAD, RT_F, 1, true, fp_t(RT_F, "y"), replicated(prm, 0), fp_neg(replicated(prm, 3)));
    }
    if (cfg->fog != FOG_LINEAR && cfg->fog_ratio != FOG_UNIT) {
        if (rev) {
            fp_op(p, FOP_ADD, RT_F, 1, false, fp_neg(f), fp_c(fp_const(p, 1.0f, 0.0f, 0.0f, 0.0f), "x"), z);
        }
        if (sq) {
            fp_op(p, FOP_MUL, RT_F, 1, false, fp_neg(f), f, z);
        }
        if (!sq || !fp_scale_last(p, RT_F, RT_F, 1, 8.0f, false)) {
            fp_op(p, FOP_MUL, RT_F, 1, false, f, fp_c(fp_const(p, sq ? 8.0f : -8.0f, 0.0f, 0.0f, 0.0f), "x"), z);
        }
        fp_op(p, FOP_EX2, RT_F, 1, false, f, z, z);
    }
    if (cfg->fog != FOG_LINEAR && !rev) {
        // f is what stays of the colour.
        fp_op(p, FOP_ADD, RT_G, 7, false, c, fp_neg(col), z);
        fp_op(p, FOP_MAD, 1, 7, false, fp_t(RT_G, NULL), f, col);
    } else {
        fp_op(p, FOP_ADD, RT_G, 7, false, col, fp_neg(c), z);
        fp_op(p, FOP_MAD, 1, 7, false, fp_t(RT_G, NULL), f, c);
    }
}

// The depth from the last texel sampled, unswapped, as Dolphin's PixelShaderGen: its bytes weighted by the type,
// plus the bias (and the fragment's depth for ADD), into R12.x in 0..1. Fog then reads it.
static void gen_ztex(const TevConfig* cfg, FpProg* p)
{
    static const float weights[3][4] = { { 0, 0, 0, 1 }, { 1, 0, 0, 256 }, { 65536, 256, 1, 0 } };
    const float* w = weights[cfg->ztex_type > ZTT_U24 ? ZTT_U24 : cfg->ztex_type];
    FpSrc z = fp_t(0, NULL), t = fp_t(RT_Z, NULL);
    int kw = fp_const(p, w[0], w[1], w[2], w[3]);
    // A 24-bit depth is normalized by 2^24, also the scale gen_fog uses.
    int k = fp_const(p, 255.0f, 0.5f, 16777215.0f, 1.0f / 16777216.0f);
    int kb = fp_const(p, cfg->ztex_bias, -16777216.0f, 16777216.0f - cfg->ztex_bias, 16777216.0f);
    bool sampled = false;
    int i;

    for (i = 0; i < cfg->nstages; i++) {
        sampled |= cfg->st[i].tex >= 0;
    }
    if (sampled) {
        fp_op(p, FOP_MUL, RT_Z, 0xF, false, fp_t(RT_TEX, NULL), fp_c(k, "x"), z);
        // Whole bytes first: the weighted sum is then exact in float.
        fp_op(p, FOP_ADD, RT_Z, 0xF, false, t, fp_c(k, "y"), z);
        fp_op(p, FOP_FLR, RT_Z, 0xF, false, t, z, z);
        fp_op(p, FOP_DP4, RT_Z, 1, false, t, fp_c(kw, NULL), z);
    } else {
        fp_op(p, FOP_MOV, RT_Z, 1, false, fp_c(fp_const(p, 0, 0, 0, 0), "x"), z, z);
    }
    if (cfg->ztex_op == ZT_ADD) {
        fp_op(p, FOP_MUL, RT_Z, 4, false, fp_in(FIN_WPOS, "z"), fp_c(k, "z"), z);
        fp_op(p, FOP_FLR, RT_Z, 4, false, fp_t(RT_Z, "z"), z, z);
        // Wrap before adding: sums above 2^24 would lose their low bit in float.
        fp_op(p, FOP_ADD, RT_Z, 8, false, fp_c(kb, "w"), fp_neg(fp_t(RT_Z, "z")), z);
        fp_op(p, FOP_SGE, RT_Z, 2, false, fp_t(RT_Z, "x"), fp_t(RT_Z, "w"), z);
        fp_op(p, FOP_MAD, RT_Z, 2, false, fp_t(RT_Z, "y"), fp_c(kb, "y"), fp_t(RT_Z, "z"));
        fp_op(p, FOP_ADD, RT_Z, 1, false, fp_t(RT_Z, "x"), fp_t(RT_Z, "y"), z);
    }
    fp_op(p, FOP_SGE, RT_Z, 2, false, fp_t(RT_Z, "x"), fp_c(kb, "z"), z);
    fp_op(p, FOP_MAD, RT_Z, 2, false, fp_t(RT_Z, "y"), fp_c(kb, "y"), fp_c(kb, "x"));
    fp_op(p, FOP_ADD, RT_Z, 1, false, fp_t(RT_Z, "x"), fp_t(RT_Z, "y"), z);
    fp_op(p, FOP_MUL, RT_Z, 1, false, fp_t(RT_Z, "x"), fp_c(k, "w"), z);
}

// The texel at the texcoord plus the GX offset, as Dolphin's GeometryShaderGen: across a point, s and t from 0 at
// the lower left to the offset at the upper right (the sprite's t runs down); across a line, s at the middle.
static void tex_offset(const TevConfig* cfg, FpProg* p, const TevStage* st)
{
    FpSrc z = fp_t(0, NULL), r = fp_t(RT_TC, NULL);

    // xyxy: only s and t are interpolated.
    if (cfg->tco_kind == TCO_POINT) {
        int k = fp_const(p, cfg->tco, -cfg->tco, 0.0f, cfg->tco);

        fp_op(p, FOP_MOV, RT_TC, 3, false, fp_in(FIN_SPRITE, "xyxy"), z, z);
        fp_op(p, FOP_MAD, RT_TC, 3, false, r, fp_c(k, "xyxy"), fp_c(k, "zwzw"));
        fp_op(p, FOP_ADD, RT_TC, 3, false, r, fp_in(FIN_TC0 + st->texcoord, "xyxy"), z);
    } else {
        int k = fp_const(p, cfg->tco * 0.5f, 0.0f, 0.0f, 0.0f);

        fp_op(p, FOP_MOV, RT_TC, 3, false, fp_in(FIN_TC0 + st->texcoord, "xyxy"), z, z);
        fp_op(p, FOP_ADD, RT_TC, 1, false, r, fp_c(k, "x"), z);
    }
    fp_tex_t(p, RT_TEX, RT_TC, st->tex);
}

// Texcoord c's s and t times (x, y), into RT_F.
static void scaled_coord(FpProg* p, int c, bool proj, float x, float y)
{
    FpSrc z = fp_t(0, NULL);
    int k = fp_const(p, x, y, 0.0f, 0.0f);

    if (proj) {
        fp_op(p, FOP_MOV, RT_F, 0xB, false, fp_in(FIN_TC0 + c, NULL), z, z);
        fp_op(p, FOP_RCP, RT_F, 8, false, fp_t(RT_F, "w"), z, z);
        fp_op(p, FOP_MUL, RT_F, 3, false, fp_t(RT_F, NULL), fp_t(RT_F, "w"), z);
        fp_op(p, FOP_MUL, RT_F, 3, false, fp_t(RT_F, NULL), fp_c(k, "xyxy"), z);
    } else {
        // xyxy: only s and t are interpolated.
        fp_op(p, FOP_MUL, RT_F, 3, false, fp_in(FIN_TC0 + c, "xyxy"), fp_c(k, "xyxy"), z);
    }
}

// The offset of an indirect stage without wraps, small fields or a sum with other stages: the lookup's own coordinates, into
// RT_F, straight from the texel. It stays unrounded, where the GameCube has whole 1/256 of its range. *have: as gen_indirect, plus
// 16 for a texel as it was sampled.
static bool gen_indirect_short(const TevConfig* cfg, FpProg* p, const TevStage* st, bool last, int* have)
{
    const TevIndirect* in = &cfg->ind[st->ind - 1];
    const float bias = -128.0f / 255.0f;
    FpSrc z = fp_t(0, NULL), t = fp_t(RT_IND, "wzyw");
    float k[2][3], add[2] = { 0, 0 };
    const s8* row;
    int i, j, at[2] = { 0, 0 };

    if (!simplify || st->tex < 0 || st->proj || in->proj || st->ind_mtx == 0 || st->ind_fmt != ITF_8 || st->ind_prev ||
        !last || st->ind_wrap[0] != ITW_OFF || st->ind_wrap[1] != ITW_OFF || st->ind_size[0] * st->ind_inv[0] != 1.0f ||
        st->ind_size[1] * st->ind_inv[1] != 1.0f) {
        return false;
    }
    row = cfg->min[st->ind_mtx - 1];
    if (*have != st->ind - 1 + 16) {
        if (in->scale[0] == 1.0f && in->scale[1] == 1.0f) {
            fp_tex(p, RT_IND, in->texcoord, in->tex);
        } else {
            scaled_coord(p, in->texcoord, false, in->scale[0], in->scale[1]);
            fp_tex_t(p, RT_IND, RT_F, in->tex);
        }
        *have = st->ind - 1 + 16;
    }
    if (row[0] < 0 && row[1] < 0) {
        int terms = 0;

        // One texel component at most for each coordinate, as a rule: a single multiply and add.
        for (i = 0; i < 2; i++) {
            const float* m = cfg->mval[st->ind_mtx - 1][i];
            int n = 0;

            for (j = 0; j < 3; j++) {
                k[i][j] = m[j] * 255.0f * st->ind_inv[i];
                if (k[i][j] != 0.0f) {
                    n++;
                    at[i] = j;
                    add[i] += st->ind_bias >> j & 1 ? k[i][j] * bias : 0.0f;
                }
            }
            terms = n > terms ? n : terms;
        }
        if (terms <= 1) {
            static const char from[] = "wzy";
            char swz[5] = { from[at[0]], from[at[1]], from[at[1]], from[at[1]], 0 };

            fp_op(p, FOP_MAD, RT_F, 3, false, fp_t(RT_IND, swz),
                  fp_c(fp_const(p, k[0][at[0]], k[1][at[1]], 0.0f, 0.0f), "xyxy"), fp_in(FIN_TC0 + st->texcoord, "xyxy"));
            if (add[0] != 0.0f || add[1] != 0.0f) {
                fp_op(p, FOP_ADD, RT_F, 3, false, fp_t(RT_F, NULL), fp_c(fp_const(p, add[0], add[1], 0.0f, 0.0f), "xyxy"), z);
            }
            return true;
        }
    }
    if (st->ind_bias != 0) {
        fp_op(p, FOP_ADD, RT_F, 7, false, t,
              fp_c(fp_const(p, st->ind_bias & 1 ? bias : 0.0f, st->ind_bias & 2 ? bias : 0.0f,
                            st->ind_bias & 4 ? bias : 0.0f, 0.0f), NULL), z);
        t = fp_t(RT_F, NULL);
    }
    for (i = 0; i < 2; i++) {
        const float* m = cfg->mval[st->ind_mtx - 1][i];

        fp_op(p, FOP_DP3, RT_G, 1 << i, false, t,
              row[i] >= 0 ? fp_in(row[i], NULL) : fp_c(fp_const(p, m[0], m[1], m[2], 0.0f), NULL), z);
    }
    fp_op(p, FOP_MAD, RT_F, 3, false, fp_t(RT_G, NULL),
          fp_c(fp_const(p, 255.0f * st->ind_inv[0], 255.0f * st->ind_inv[1], 0.0f, 0.0f), "xyxy"),
          fp_in(FIN_TC0 + st->texcoord, "xyxy"));
    return true;
}

// The stage's coordinates in texels, into RT_TC, as Dolphin's PixelShaderGen but without its rounding down to 1/128
// of a texel. *have: the indirect stage whose texel is in RT_IND, -1 for none.
static void gen_indirect(const TevConfig* cfg, FpProg* p, const TevStage* st, int* have)
{
    static const float wraps[7] = { 0, 256, 128, 64, 32, 16, 0 };
    FpSrc z = fp_t(0, NULL), f = fp_t(RT_F, NULL);
    float mul[2], back[2];
    int wrapped = 0, i;

    if (st->ind_mtx != 0) {
        const TevIndirect* in = &cfg->ind[st->ind - 1];
        const s8* row = cfg->min[st->ind_mtx - 1];

        if (*have != st->ind - 1) {
            int k = fp_const(p, 255.0f, 0.5f, 0.0f, 0.0f);

            scaled_coord(p, in->texcoord, in->proj, in->scale[0], in->scale[1]);
            fp_tex_t(p, RT_IND, RT_F, in->tex);
            // s, t and u come from alpha, blue and green.
            fp_op(p, FOP_MAD, RT_IND, 7, false, fp_t(RT_IND, "wzyw"), fp_c(k, "x"), fp_c(k, "y"));
            fp_op(p, FOP_FLR, RT_IND, 7, false, fp_t(RT_IND, NULL), z, z);
            *have = st->ind - 1;
        }
        if (st->ind_fmt == ITF_8) {
            fp_op(p, FOP_MOV, RT_F, 7, false, fp_t(RT_IND, NULL), z, z);
        } else {
            // The low bits: the high ones are for the bump alpha.
            float n = (float) (64 >> st->ind_fmt);
            int k = fp_const(p, 1.0f / n, n, 0.0f, 0.0f);

            fp_op(p, FOP_MUL, RT_F, 7, false, fp_t(RT_IND, NULL), fp_c(k, "x"), z);
            fp_op(p, FOP_FRC, RT_F, 7, false, f, z, z);
            fp_op(p, FOP_MUL, RT_F, 7, false, f, fp_c(k, "y"), z);
        }
        if (st->ind_bias != 0) {
            float b = st->ind_fmt == ITF_8 ? -128.0f : 1.0f;
            int k = fp_const(p, st->ind_bias & 1 ? b : 0.0f, st->ind_bias & 2 ? b : 0.0f,
                             st->ind_bias & 4 ? b : 0.0f, 0.0f);

            fp_op(p, FOP_ADD, RT_F, 7, false, f, fp_c(k, NULL), z);
        }
        for (i = 0; i < 2; i++) {
            const float* m = cfg->mval[st->ind_mtx - 1][i];

            fp_op(p, FOP_DP3, RT_G, 1 << i, false, f,
                  row[i] >= 0 ? fp_in(row[i], NULL) : fp_c(fp_const(p, m[0], m[1], m[2], 0.0f), NULL), z);
        }
    }
    for (i = 0; i < 2; i++) {
        int w = st->ind_wrap[i];

        mul[i] = w == ITW_OFF ? st->ind_size[i] : w >= ITW_0 ? 0.0f : st->ind_size[i] / wraps[w];
        back[i] = w == ITW_OFF || w >= ITW_0 ? 1.0f : wraps[w];
        wrapped |= (w != ITW_OFF && w < ITW_0) << i;
    }
    scaled_coord(p, st->texcoord, st->proj, mul[0], mul[1]);
    if (wrapped) {
        fp_op(p, FOP_FRC, RT_F, wrapped, false, f, z, z);
        fp_op(p, FOP_MUL, RT_F, 3, false, f, fp_c(fp_const(p, back[0], back[1], 0.0f, 0.0f), "xyxy"), z);
    }
    if (st->ind_mtx != 0) {
        fp_op(p, FOP_ADD, RT_F, 3, false, f, fp_t(RT_G, NULL), z);
    }
    if (st->ind_prev) {
        fp_op(p, FOP_ADD, RT_TC, 3, false, fp_t(RT_TC, NULL), f, z);
    } else {
        fp_op(p, FOP_MOV, RT_TC, 3, false, f, z, z);
    }
}

// The constant destination alpha: PREV's alpha becomes dst_pass or dst_fail by the alpha test.
static void gen_dst_alpha(const TevConfig* cfg, FpProg* p)
{
    FpSrc z = fp_t(0, NULL), t = fp_t(RT_F, "x");
    int func = cfg->dst_func, k;
    bool eq = func == 2 || func == 5;
    // The test passes from the reference on: greater or equal, or "not less".
    float edge = (float) cfg->dst_ref + (func == 3 || func == 4 ? 0.5f : -0.5f);
    bool below = func == 1 || func == 2 || func == 3;

    if (cfg->dst_mul) {
        // The blend unit clamps both before it multiplies them.
        fp_op(p, FOP_MOV, 1, 0xF, true, fp_t(1, NULL), z, z);
        fp_op(p, FOP_MUL, 1, 0x7, false, fp_t(1, NULL), fp_t(1, "w"), z);
    }
    if (func == 0 || func == 7) {
        fp_op(p, FOP_MOV, 1, 8, false, fp_c(fp_const(p, func ? cfg->dst_pass : cfg->dst_fail, 0, 0, 0), "x"), z, z);
        return;
    }
    k = fp_const(p, 255.0f, 0.5f, eq ? -(float) cfg->dst_ref : edge, 0.0f);
    fp_op(p, FOP_MAD, RT_F, 1, false, fp_t(1, "w"), fp_c(k, "x"), fp_c(k, "y"));
    fp_op(p, FOP_FLR, RT_F, 1, false, t, z, z);
    if (eq) {
        fp_op(p, FOP_ADD, RT_F, 1, false, t, fp_c(k, "z"), z);
        fp_op(p, FOP_MUL, RT_F, 1, false, t, t, z);
    }
    fp_op(p, below ? FOP_SLT : FOP_SGE, RT_F, 1, false, t, fp_c(k, eq ? "y" : "z"), z);
    k = fp_const(p, cfg->dst_pass - cfg->dst_fail, cfg->dst_fail, 0.0f, 0.0f);
    fp_op(p, FOP_MAD, 1, 8, false, t, fp_c(k, "x"), fp_c(k, "y"));
}

// The temps that hold colours or factors. The GameCube's colours have 8 to 11 bits, and a half register's 11 bits of
// mantissa hold them. Depths, texcoords and what compares and indirect offsets put into RT_G stay full.
static u32 half_temps(const TevConfig* cfg)
{
    u32 half = 0x3FE | 1u << RT_G;
    int i;

    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];

        if (st->ind != 0 || st->col.op >= TO_GT || st->alp.op >= TO_GT) {
            half &= ~(1u << RT_G);
        }
    }
    return half;
}

static bool unit_range(float x)
{
    return x >= 0.0f && x <= 1.0f;
}

int tev_gen(const TevConfig* cfg, FpProg* p)
{
    Gen g;
    FpSrc z = fp_t(0, NULL);
    u32 read = tev_regs_read(cfg);
    bool ztex = (cfg->ztex_op == ZT_ADD || cfg->ztex_op == ZT_REPLACE) &&
                (!cfg->early_depth || cfg->fog != FOG_NONE);
    int r, i, slots, have = -1;

    fp_init(p);
    p->half = ztex ? 0 : half_temps(cfg);
    memset(&g, 0, sizeof(g));
    g.p = p;
    for (r = 0; r < 4; r++) {
        g.input[r][0] = g.input[r][1] = -1;
        if (!(read & (1u << r))) {
            continue;
        }
        if (cfg->rin[r] >= 0) {
            g.input[r][0] = g.input[r][1] = cfg->rin[r];
        } else {
            g.ranged[r][0] = unit_range(cfg->reg[r][0]) && unit_range(cfg->reg[r][1]) && unit_range(cfg->reg[r][2]);
            g.ranged[r][1] = unit_range(cfg->reg[r][3]);
        }
        if (cfg->rin[r] >= 0) {
            fp_op(p, FOP_MOV, 1 + r, 0xF, false, fp_in(cfg->rin[r], NULL), z, z);
        } else {
            fp_op(p, FOP_MOV, 1 + r, 0xF, false,
                  fp_c(fp_const(p, cfg->reg[r][0], cfg->reg[r][1], cfg->reg[r][2], cfg->reg[r][3]), NULL), z, z);
        }
    }
    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];

        bool ready = st->ind != 0 &&
                     gen_indirect_short(cfg, p, st, i + 1 >= cfg->nstages || !cfg->st[i + 1].ind_prev, &have);

        if (st->ind != 0 && !ready) {
            gen_indirect(cfg, p, st, &have);
        }
        if (st->tex >= 0) {
            if (ready) {
                fp_tex_t(p, RT_TEX, RT_F, st->tex);
            } else if (st->ind != 0) {
                fp_op(p, FOP_MUL, RT_F, 3, false, fp_t(RT_TC, NULL),
                      fp_c(fp_const(p, st->ind_inv[0], st->ind_inv[1], 0.0f, 0.0f), "xyxy"), z);
                fp_tex_t(p, RT_TEX, RT_F, st->tex);
            } else if (st->proj) {
                fp_txp(p, RT_TEX, st->texcoord, st->tex);
            } else if (cfg->tco_kind != TCO_NONE && ((cfg->tco_mask >> st->texcoord) & 1)) {
                tex_offset(cfg, p, st);
            } else {
                fp_tex(p, RT_TEX, st->texcoord, st->tex);
            }
        }
        if (simplify && st->col.op < TO_GT && st->alp.op < TO_GT) {
            stage_simple(&g, cfg, st);
            continue;
        }
        if (simplify && stage_compare(&g, cfg, st)) {
            continue;
        }
        load_operand(p, RT_A, color_in(cfg, st, st->col.a), alpha_in(cfg, st, st->alp.a), true);
        load_operand(p, RT_B, color_in(cfg, st, st->col.b), alpha_in(cfg, st, st->alp.b), true);
        load_operand(p, RT_C, color_in(cfg, st, st->col.c), alpha_in(cfg, st, st->alp.c), true);
        load_operand(p, RT_D, color_in(cfg, st, st->col.d), alpha_in(cfg, st, st->alp.d), false);
        if (st->col.op >= TO_GT || st->alp.op >= TO_GT) {
            gen_compares(p, st);
        }
        if (st->col.op < TO_GT || st->alp.op < TO_GT) {
            // b - a, then a + (b - a) * c: the lerp of TEV's (1 - c) * a + c * b
            fp_op(p, FOP_ADD, RT_B, 0xF, false, fp_t(RT_B, NULL), fp_neg(fp_t(RT_A, NULL)), z);
            fp_op(p, FOP_MAD, RT_B, 0xF, false, fp_t(RT_B, NULL), fp_t(RT_C, NULL), fp_t(RT_A, NULL));
        }
        if (comb_same(&st->col, &st->alp)) {
            finish(p, &st->col, 0xF);
        } else {
            finish(p, &st->col, 0x7);
            finish(p, &st->alp, 0x8);
        }
        if (st->col.dest == st->alp.dest) {
            fp_op(p, FOP_MOV, 1 + st->col.dest, 0xF, false, fp_t(RT_B, NULL), z, z);
        } else {
            fp_op(p, FOP_MOV, 1 + st->col.dest, 0x7, false, fp_t(RT_B, NULL), z, z);
            fp_op(p, FOP_MOV, 1 + st->alp.dest, 0x8, false, fp_t(RT_B, NULL), z, z);
        }
        g.ranged[st->col.dest][0] = st->col.clamp != 0;
        g.ranged[st->alp.dest][1] = st->alp.clamp != 0;
        g.input[st->col.dest][0] = g.input[st->alp.dest][1] = -1;
    }
    if (ztex) {
        gen_ztex(cfg, p);
    }
    if (cfg->fog != FOG_NONE) {
        gen_fog(cfg, p, ztex ? fp_t(RT_Z, "x") : fp_in(FIN_WPOS, "z"));
    }
    if (cfg->dst_on) {
        gen_dst_alpha(cfg, p);
    }
    fp_op(p, FOP_MOV, FP_OUT, 0xF, false, fp_t(1, NULL), z, z);
    p->drop_zero = cfg->drop_zero;
    // The depth export register.
    if (ztex && !cfg->early_depth) {
        fp_op(p, FOP_MOV, 1, 4, false, fp_t(RT_Z, "x"), z, z);
        p->depth = true;
    }
    slots = fp_end(p);
    return p->err ? -1 : slots;
}

static float sat(float x)
{
    return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
}

// The program's alpha, TEV_VARIES where it is not known: with the textures of tex_opaque giving 1, and those of tex_clear 0.
static float alpha_known(const TevConfig* cfg, const float konst[4][4], const float reg[4], const float ras[2],
                         u32 tex_opaque, u32 tex_clear)
{
    float R[4];
    int i, k;

    memcpy(R, reg, sizeof(R));
    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];
        const TevComb* cb = &st->alp;
        const u8 sel[4] = { cb->a, cb->b, cb->c, cb->d };
        float in[4], t, r = TEV_VARIES;

        for (k = 0; k < 4; k++) {
            float v = 0.0f;

            switch (sel[k]) {
            case CA_APREV: case CA_A0: case CA_A1: case CA_A2:
                v = R[sel[k] - CA_APREV];
                break;
            case CA_TEXA:
                v = st->tex < 0 || (((tex_opaque >> st->tex) & 1) && st->tex_swap[3] == 3) ? 1.0f
                    : ((tex_clear >> st->tex) & 1) && st->tex_swap[3] == 3 ? 0.0f : TEV_VARIES;
                break;
            case CA_RASA:
                v = st->ras == RAS_ZERO ? 0.0f : st->ras_swap[3] == 3 ? ras[st->ras] : TEV_VARIES;
                break;
            case CA_KONST:
                v = st->kasel < 8 ? (float) k_fixed[st->kasel] / 255.0f
                    : st->kasel < 0x10 ? 0.0f : konst[st->kasel & 3][(st->kasel - 0x10) >> 2];
                break;
            default:
                break;
            }
            in[k] = v == TEV_VARIES || k == 3 ? v : sat(v);
        }
        t = in[2] == 0.0f || in[0] == in[1] ? in[0] : in[2] == 1.0f ? in[1]
            : in[0] != TEV_VARIES && in[1] != TEV_VARIES && in[2] != TEV_VARIES ? in[0] + (in[1] - in[0]) * in[2]
            : TEV_VARIES;
        if (t != TEV_VARIES && in[3] != TEV_VARIES && cb->op < TO_GT) {
            r = ((cb->op ? in[3] - t : in[3] + t) + k_bias[cb->bias]) * k_scale[cb->scale];
            r = cb->clamp ? sat(r) : r;
        }
        R[cb->dest] = r;
    }
    return R[0];
}

bool tev_alpha_one(const TevConfig* cfg, const float konst[4][4], const float reg[4], const float ras[2], u32 tex_opaque)
{
    return alpha_known(cfg, konst, reg, ras, tex_opaque, 0) >= 1.0f;
}

bool tev_alpha_zero(const TevConfig* cfg, const float konst[4][4], const float reg[4], const float ras[2], u32 tex_opaque,
                    u32 tex_clear)
{
    const float alpha = alpha_known(cfg, konst, reg, ras, tex_opaque, tex_clear);

    return alpha != TEV_VARIES && alpha <= 0.0f;
}

static float ref_konst(const TevConfig* cfg, int sel, int ch, bool alpha)
{
    if (sel < 8) {
        return k_fixed[sel] / 255.0f;
    }
    if (sel < 0x10) {
        return alpha || sel < 0x0C ? 0.0f : cfg->kval[sel - 0x0C][ch];
    }
    return cfg->kval[sel & 3][(sel - 0x10) >> 2];
}

void tev_ref(const TevConfig* cfg, const float ras[2][4], const float tex[8][4], float depth, float out[4])
{
    float R[4][4], T[4] = { 0, 0, 0, 0 };
    int i, ch, k;

    memcpy(R, cfg->reg, sizeof(R));
    for (i = 0; i < cfg->nstages; i++) {
        const TevStage* st = &cfg->st[i];
        const u8 csel[4] = { st->col.a, st->col.b, st->col.c, st->col.d };
        const u8 asel[4] = { st->alp.a, st->alp.b, st->alp.c, st->alp.d };
        float Ts[4], Rs[4] = { 0, 0, 0, 0 }, in[4][4], res[4];

        if (st->tex >= 0) {
            memcpy(T, tex[st->tex], sizeof(T));
        } else {
            T[0] = T[1] = T[2] = T[3] = 1.0f;
        }
        for (ch = 0; ch < 4; ch++) {
            Ts[ch] = T[st->tex_swap[ch]];
            if (st->ras != RAS_ZERO) {
                Rs[ch] = ras[st->ras][st->ras_swap[ch]];
            }
        }
        for (k = 0; k < 4; k++) {
            float v;

            for (ch = 0; ch < 3; ch++) {
                switch (csel[k]) {
                case CC_CPREV: v = R[0][ch]; break;
                case CC_APREV: v = R[0][3]; break;
                case CC_C0: v = R[1][ch]; break;
                case CC_A0: v = R[1][3]; break;
                case CC_C1: v = R[2][ch]; break;
                case CC_A1: v = R[2][3]; break;
                case CC_C2: v = R[3][ch]; break;
                case CC_A2: v = R[3][3]; break;
                case CC_TEXC: v = Ts[ch]; break;
                case CC_TEXA: v = Ts[3]; break;
                case CC_RASC: v = Rs[ch]; break;
                case CC_RASA: v = Rs[3]; break;
                case CC_ONE: v = 1.0f; break;
                case CC_HALF: v = 0.5f; break;
                case CC_KONST: v = ref_konst(cfg, st->kcsel, ch, false); break;
                default: v = 0.0f;
                }
                in[k][ch] = k < 3 ? sat(v) : v;
            }
            switch (asel[k]) {
            case CA_APREV: v = R[0][3]; break;
            case CA_A0: v = R[1][3]; break;
            case CA_A1: v = R[2][3]; break;
            case CA_A2: v = R[3][3]; break;
            case CA_TEXA: v = Ts[3]; break;
            case CA_RASA: v = Rs[3]; break;
            case CA_KONST: v = ref_konst(cfg, st->kasel, 3, true); break;
            default: v = 0.0f;
            }
            in[k][3] = k < 3 ? sat(v) : v;
        }
        for (ch = 0; ch < 4; ch++) {
            const TevComb* cb = ch < 3 ? &st->col : &st->alp;
            float t = in[0][ch] + (in[1][ch] - in[0][ch]) * in[2][ch];
            float r = cb->op ? in[3][ch] - t : in[3][ch] + t;

            if (cb->op >= TO_GT) {
                u32 v[2] = { 0, 0 };

                for (k = 0; k < 2; k++) {
                    int c;

                    for (c = 0; c < 3 && c <= cb->scale; c++) {
                        v[k] |= (u32) floorf(in[k][c] * 255.0f + 0.5f) << (8 * c);
                    }
                    if (cb->scale == TW_EACH) {
                        v[k] = (u32) floorf(in[k][ch] * 255.0f + 0.5f);
                    }
                }
                r = in[3][ch] + ((cb->op == TO_GT ? v[0] > v[1] : v[0] == v[1]) ? in[2][ch] : 0.0f);
            } else {
                r = (r + k_bias[cb->bias]) * k_scale[cb->scale];
            }
            res[ch] = cb->clamp ? sat(r) : r;
        }
        for (ch = 0; ch < 3; ch++) {
            R[st->col.dest][ch] = res[ch];
        }
        R[st->alp.dest][3] = res[3];
    }
    if (cfg->fog != FOG_NONE) {
        const float* f = cfg->fog_param;
        float zs = depth * 16777216.0f, ze, fog;

        ze = cfg->fog_ortho ? zs * f[0] - f[3] : f[0] / (f[1] - zs * f[2]) - f[3];
        fog = sat(ze);
        switch (cfg->fog) {
        case FOG_EXP: fog = 1.0f - exp2f(-8.0f * fog); break;
        case FOG_EXP2: fog = 1.0f - exp2f(-8.0f * fog * fog); break;
        case FOG_REV_EXP: fog = exp2f(-8.0f * (1.0f - fog)); break;
        case FOG_REV_EXP2: fog = exp2f(-8.0f * (1.0f - fog) * (1.0f - fog)); break;
        default: break;
        }
        for (ch = 0; ch < 3; ch++) {
            R[0][ch] += (cfg->fog_color[ch] - R[0][ch]) * fog;
        }
    }
    if (cfg->dst_on) {
        int a = (int) floorf((cfg->dst_mul ? sat(R[0][3]) : R[0][3]) * 255.0f + 0.5f), ref = cfg->dst_ref;
        bool pass[8] = { false, a < ref, a == ref, a <= ref, a > ref, a != ref, a >= ref, true };

        for (ch = 0; ch < 3 && cfg->dst_mul; ch++) {
            R[0][ch] = sat(R[0][ch]) * sat(R[0][3]);
        }
        R[0][3] = pass[cfg->dst_func & 7] ? cfg->dst_pass : cfg->dst_fail;
    }
    memcpy(out, R[0], sizeof(float) * 4);
}

int copy_gen(const float colmat[28], bool depth, FpProg* p)
{
    FpSrc z = fp_t(0, NULL);
    bool whole = true, same = true, sum = false; // 8-bit channels, the identity, something to add
    int mask, half, inv, j, slots, last = 1;

    for (j = 0; j < 16; j++) {
        whole &= colmat[20 + j / 4] == 255.0f;
        same &= colmat[j] == (j % 5 == 0 ? 1.0f : 0.0f);
        sum |= colmat[16 + j / 4] != 0.0f;
    }
    fp_init(p);
    p->half = 1u << 1 | 1u << 2;
    fp_tex(p, 1, 0, 0);
    // A Z24S8 word read as A8R8G8B8 is (Z mid, Z low, stencil, Z high); Dolphin's depth texel is (high, mid, low, 1).
    if (depth) {
        fp_op(p, FOP_MOV, 1, 0xF, false, fp_t(1, "wxyz"), z, z);
        fp_op(p, FOP_MOV, 1, 8, false, fp_c(fp_const(p, 1.0f, 0.0f, 0.0f, 0.0f), "x"), z, z);
    }
    // round(t * mask) / mask: the bit depth of the destination format. The EFB's own 8 bits need none.
    if (!whole) {
        mask = fp_const(p, colmat[20], colmat[21], colmat[22], colmat[23]);
        half = fp_const(p, 0.5f, 0.5f, 0.5f, 0.5f);
        inv = fp_const(p, colmat[24], colmat[25], colmat[26], colmat[27]);
        fp_op(p, FOP_MUL, 1, 0xF, false, fp_t(1, NULL), fp_c(mask, NULL), z);
        fp_op(p, FOP_ADD, 1, 0xF, false, fp_t(1, NULL), fp_c(half, NULL), z);
        fp_op(p, FOP_FLR, 1, 0xF, false, fp_t(1, NULL), z, z);
        fp_op(p, FOP_MUL, 1, 0xF, false, fp_t(1, NULL), fp_c(inv, NULL), z);
    }
    // The row vector times the matrix whose columns are colmat[0..3], [4..7], [8..11], [12..15].
    if (!same) {
        for (j = 0; j < 4; j++) {
            const float* m = &colmat[4 * j];

            fp_op(p, FOP_DP4, 2, 1 << j, false, fp_t(1, NULL), fp_c(fp_const(p, m[0], m[1], m[2], m[3]), NULL), z);
        }
        last = 2;
    }
    if (sum) {
        fp_op(p, FOP_ADD, FP_OUT, 0xF, false, fp_t(last, NULL),
              fp_c(fp_const(p, colmat[16], colmat[17], colmat[18], colmat[19]), NULL), z);
    } else {
        fp_op(p, FOP_MOV, FP_OUT, 0xF, false, fp_t(last, NULL), z, z);
    }
    slots = fp_end(p);
    return p->err ? -1 : slots;
}

int plain_gen(FpProg* p)
{
    FpSrc z = fp_t(0, NULL);
    int slots;

    fp_init(p);
    p->half = 1u << 1;
    fp_tex(p, 1, 0, 0);
    fp_op(p, FOP_MOV, FP_OUT, 0xF, false, fp_t(1, NULL), z, z);
    slots = fp_end(p);
    return p->err ? -1 : slots;
}
