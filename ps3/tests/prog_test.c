// PC test of the generated programs: random XF states run through xf_gen's program and xf_ref, random TEV states
// through tev_gen's program and tev_ref, on the ucode interpreters. Prints the mismatches.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../gx/cut.h"
#include "../gx/rsxdev.h"
#include "../gx/tevgen.h"
#include "../gx/texblock.h"
#include "../gx/texdec.h"
#include "../gx/xfgen.h"
#include "rsx_interp.h"

#define XF_CASES 3000
// Then cases whose last texgen is an emboss of an earlier one.
#define XF_EMBOSS_CASES 1000
#define TEV_CASES 12000
#define ZTEX_CASES 3072

static u32 seed = 1;
static VpProg vp;
static FpProg fp;
static u32 ucode[8192];

static u32 rnd(void)
{
    seed = seed * 1103515245u + 12345u;
    return seed >> 8;
}

static float frand(float lo, float hi)
{
    return lo + (hi - lo) * (float) (rnd() & 0xFFFF) / 65535.0f;
}

static bool close(float a, float b, float tol)
{
    float m = fabsf(b) > 1.0f ? fabsf(b) : 1.0f;
    return fabsf(a - b) <= tol * m;
}

static int xf_fail, tev_fail, ztex_fail, dropped;

static void xf_case(int n)
{
    static float c[C_COUNT][4];
    XfKey key;
    XfIn in;
    XfOut ref;
    float out[16][4];
    int i, k, nconst = 0, slot;

    memset(&key, 0, sizeof(key));
    memset(&in, 0, sizeof(in));
    key.attrs = 1u << VA_POS;
    for (i = 1; i < 12; i++) {
        if (rnd() & 1) {
            key.attrs |= 1u << i;
        }
    }
    key.pos3 = rnd() & 1;
    // Every other case, outside rnd(): the random states stay those of the earlier runs.
    key.old_depth = (u8) (n & 1);
    key.numchans = rnd() % 3;
    key.numtexgens = n < XF_CASES ? rnd() % 5 : 2 + rnd() % 7;
    key.dualtex = rnd() & 1;
    for (i = 0; i < 4; i++) {
        key.chan[i] = rnd() & 0x7FFF;
    }
    for (i = 0; i < key.numtexgens; i++) {
        static const u8 rows[] = { 0, 1, 3, 5, 6, 7 };
        static const u8 types[] = { 0, 0, 0, 2, 3 };

        key.texinfo[i] = (rnd() & 6) | (u32) types[rnd() % 5] << 4 | (u32) rows[rnd() % 6] << 7;
        key.postinfo[i] = key.dualtex ? (rnd() % 62) | (rnd() & 1) << 8 : 0;
    }
    if (n >= XF_CASES) {
        // Within the RSX's 512 instructions: one channel, lights 0-3.
        key.numchans &= 1;
        for (i = 0; i < 4; i++) {
            key.chan[i] &= ~(0xFu << 11);
        }
        i = key.numtexgens - 1;
        key.texinfo[i] = (key.texinfo[i] & 6) | 1u << 4 | (rnd() % i) << 12 | (rnd() & 7) << 15;
        if (rnd() & 3) {
            key.attrs |= 1u << VA_BINRM | 1u << VA_TANGENT;
        }
    }
    key.tev_first = key.numtexgens;
    for (i = 0; i < XF_TEV_CONSTS && key.tev_first + nconst < 8; i++) {
        if (rnd() & 1) {
            key.tev_consts |= 1u << i;
            nconst++;
        }
    }
    if ((key.tev_consts & XF_TEV_FOG) && (n & 2)) {
        key.tev_consts |= XF_FOG_RATIO | (n & 4 ? XF_FOG_UNIT : 0);
    }
    for (i = 0; i < C_COUNT; i++) {
        for (k = 0; k < 4; k++) {
            c[i][k] = frand(-1.0f, 1.0f);
        }
    }
    for (i = 0; i < 8; i++) {
        float* l = c[C_LIGHT + LIGHT_STRIDE * i];
        float len;

        for (k = 0; k < 4; k++) {
            l[k] = frand(0.0f, 1.0f);
        }
        l[4] = frand(0.0f, 1.0f);
        l[5] = frand(0.0f, 1.0f);
        l[6] = frand(0.0f, 1.0f);
        l[8] = frand(0.5f, 1.5f);
        l[9] = frand(0.0f, 0.5f);
        l[10] = frand(0.0f, 0.5f);
        for (k = 0; k < 3; k++) {
            l[12 + k] = frand(-10.0f, 10.0f);
        }
        len = sqrtf(l[16] * l[16] + l[17] * l[17] + l[18] * l[18]);
        for (k = 0; k < 3; k++) {
            l[16 + k] /= len;
        }
    }
    for (i = 0; i < 4; i++) {
        for (k = 0; k < 4; k++) {
            c[C_CHAN + i][k] = frand(0.0f, 1.0f);
        }
    }
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 4; k++) {
            c[C_DQ + i][k] = 1.0f / (float) (1 << (rnd() % 8));
        }
    }
    c[C_MIDX][0] = (float) (3 * (rnd() % 10));
    for (k = 1; k < 4; k++) {
        c[C_MIDX][k] = (float) (30 + 3 * (rnd() % 10));
    }
    for (k = 0; k < 4; k++) {
        c[C_MIDX + 1][k] = (float) (30 + 3 * (rnd() % 10));
    }
    c[C_MIDX + 2][0] = (float) (30 + 3 * (rnd() % 10));
    c[C_MISC][0] = 0.0f;
    c[C_MISC][1] = 1.0f;
    c[C_MISC][2] = 0.5f;
    c[C_MISC][3] = 2.0f;
    for (i = 0; i < 16; i++) {
        for (k = 0; k < 4; k++) {
            in.a[i][k] = frand(-5.0f, 5.0f);
        }
        in.a[i][3] = 1.0f;
    }
    for (k = 0; k < 4; k++) {
        in.a[VA_MIDX_A][k] = (float) (k == 0 ? 3 * (rnd() % 10) : 30 + 3 * (rnd() % 10));
        in.a[VA_MIDX_B][k] = (float) (30 + 3 * (rnd() % 10));
        in.a[VA_COL0][k] = frand(0.0f, 1.0f);
        in.a[VA_COL1][k] = frand(0.0f, 1.0f);
    }
    // Absent attributes read as the RSX defaults.
    for (i = 0; i < 16; i++) {
        if (!(key.attrs & (1u << i))) {
            in.a[i][0] = in.a[i][1] = in.a[i][2] = 0.0f;
            in.a[i][3] = 1.0f;
        }
    }
    if (!key.pos3) {
        in.a[VA_POS][2] = 0.0f;
    }
    if (xf_gen(&key, &vp) < 0) {
        printf("xf case %d: generation failed (error %d)\n", n, vp.err);
        xf_fail++;
        return;
    }
    memset(out, 0, sizeof(out));
    vp_run((const u32(*)[4]) vp.w, vp.n, (const float(*)[4]) c, (const float(*)[4]) in.a, out);
    xf_ref(&key, (const float(*)[4]) c, &in, &ref);
    for (k = 0; k < 4; k++) {
        bool ok = close(out[0][k], ref.pos[k], 1e-4f) && close(out[1][k], ref.col[0][k], 1e-3f) &&
                  close(out[2][k], ref.col[1][k], 1e-3f) &&
                  // The quotient of random numbers can be of any size.
                  (!(key.tev_consts & XF_FOG_UNIT) || close(out[5][0], ref.fog, 1e-3f + fabsf(ref.fog) * 1e-2f));

        for (i = 0, slot = 0; i < 8; i++) {
            bool used = i < key.numtexgens || (i >= key.tev_first && i < key.tev_first + nconst - ((key.tev_consts & XF_FOG_UNIT) != 0));

            if (used && !close(out[7 + i][k], ref.tc[i][k], 1e-3f)) {
                ok = false;
            }
        }
        if (!ok) {
            if (xf_fail < 10) {
                printf("xf case %d component %d: pos %g/%g col0 %g/%g col1 %g/%g tc0 %g/%g (attrs %x chans %d "
                       "texgens %d)\n",
                       n, k, out[0][k], ref.pos[k], out[1][k], ref.col[0][k], out[2][k], ref.col[1][k], out[7][k],
                       ref.tc[0][k], key.attrs, key.numchans, key.numtexgens);
            }
            xf_fail++;
            return;
        }
    }
}

typedef struct Texels {
    float tex[8][4];
} Texels;

static void sample(void* user, int unit, const float coord[4], float out[4])
{
    memcpy(out, ((Texels*) user)->tex[unit], 16);
}

// How far a colour may be off: with half registers, stages that scale by 4 without a clamp scale the rounding too.
static float tev_tol;
static int regs_sum, instr_sum, off_hist[5];

// A half register can put an alpha within a tenth of the middle between two whole ones on either side of it.
static bool edge_alpha(const TevConfig* cfg, const float ras[2][4], const float tex[8][4], float depth)
{
    TevConfig plain = *cfg;
    float out[4];

    plain.dst_on = 0;
    tev_ref(&plain, ras, tex, depth, out);
    return cfg->dst_on && fabsf(out[3] * 255.0f - floorf(out[3] * 255.0f) - 0.5f) < 0.1f * (1.0f + fabsf(out[3]));
}

static void tev_case(int n)
{
    TevConfig cfg;
    Texels tx;
    float in[16][4], ras[2][4], out[4], ref[4], depth;
    int i, k, words, slot = 0;
    bool few = rnd() & 1, kept;

    memset(&cfg, 0, sizeof(cfg));
    memset(in, 0, sizeof(in));
    cfg.nstages = 1 + rnd() % 4;
    if (rnd() % 3 == 0) {
        cfg.dst_on = 1;
        cfg.dst_func = (u8) (rnd() % 8);
        cfg.dst_ref = (u8) rnd();
        cfg.dst_pass = (float) (rnd() & 255) / 255.0f;
        cfg.dst_mul = (u8) (rnd() & 1);
        cfg.dst_fail = rnd() & 1 ? 1.0f : 0.0f;
    }
    for (i = 0; i < 4; i++) {
        for (k = 0; k < 4; k++) {
            cfg.kval[i][k] = frand(0.0f, 1.0f);
            cfg.reg[i][k] = frand(-0.5f, 1.5f);
        }
        cfg.kin[i] = -1;
        cfg.rin[i] = -1;
        if ((rnd() & 1) && slot < 7) {
            cfg.kin[i] = (s8) (FIN_TC0 + slot);
            memcpy(in[FIN_TC0 + slot++], cfg.kval[i], 16);
        }
        if ((rnd() & 1) && slot < 7) {
            cfg.rin[i] = (s8) (FIN_TC0 + slot);
            memcpy(in[FIN_TC0 + slot++], cfg.reg[i], 16);
        }
    }
    for (i = 0; i < cfg.nstages; i++) {
        TevStage* st = &cfg.st[i];
        TevComb* cb[2] = { &st->col, &st->alp };
        int j;

        for (j = 0; j < 2; j++) {
            int nsel = j == 0 ? 16 : 8;

            cb[j]->a = (u8) (rnd() % nsel);
            cb[j]->b = (u8) (rnd() % nsel);
            cb[j]->c = (u8) (rnd() % nsel);
            cb[j]->d = (u8) (rnd() % nsel);
            cb[j]->op = rnd() & 1;
            cb[j]->bias = (u8) (rnd() % 3);
            cb[j]->scale = (u8) (rnd() % 4);
            if (rnd() % 3 == 0) {
                cb[j]->op += TO_GT;
                cb[j]->bias = 0;
                if (j == 0 && rnd() & 1) {
                    // Two texels: this stage's and one a stage before left in a register.
                    cb[j]->a = CC_TEXC;
                    cb[j]->b = (u8) (2 * (rnd() % 4));
                }
            }
            cb[j]->clamp = rnd() & 1;
            cb[j]->dest = (u8) (rnd() % 4);
        }
        st->tex = (rnd() % 3) ? (s8) (rnd() % 8) : -1;
        st->texcoord = (u8) (rnd() % 2);
        st->ras = (u8) (rnd() % 3);
        for (k = 0; k < 4; k++) {
            st->ras_swap[k] = (u8) (rnd() % 4);
            st->tex_swap[k] = (u8) (rnd() % 4);
        }
        st->kcsel = (u8) (rnd() % 0x20);
        st->kasel = (u8) (rnd() % 0x20);
    }
    if (rnd() & 1) {
        static const u8 types[] = { FOG_LINEAR, FOG_EXP, FOG_EXP2, FOG_REV_EXP, FOG_REV_EXP2 };

        cfg.fog = types[rnd() % 5];
        cfg.fog_ortho = rnd() & 1;
        cfg.fog_param[0] = cfg.fog_ortho ? frand(0.5f, 2.0f) / 16777216.0f : frand(0.5f, 2.0f) * 16777216.0f;
        cfg.fog_param[1] = frand(1.6e7f, 3.3e7f);
        cfg.fog_param[2] = 0.5f;
        cfg.fog_param[3] = frand(0.0f, 0.5f);
        for (k = 0; k < 3; k++) {
            cfg.fog_color[k] = frand(0.0f, 1.0f);
        }
        cfg.fog_pin = cfg.fog_cin = -1;
        if (!cfg.fog_ortho && slot < 7 && rnd() % 3 == 0) {
            // The vertex program's fog, from the depth below.
            cfg.fog_ratio = FOG_RATIO;
            cfg.fog_pin = (s8) (FIN_TC0 + slot++);
        } else if ((rnd() & 1) && slot < 7) {
            cfg.fog_pin = (s8) (FIN_TC0 + slot);
            memcpy(in[FIN_TC0 + slot++], cfg.fog_param, 16);
        }
        if ((rnd() & 1) && slot < 7) {
            cfg.fog_cin = (s8) (FIN_TC0 + slot);
            memcpy(in[FIN_TC0 + slot++], cfg.fog_color, 16);
        }
    }
    for (i = 0; i < 2; i++) {
        for (k = 0; k < 4; k++) {
            ras[i][k] = frand(0.0f, 1.0f);
            in[FIN_COL0 + i][k] = ras[i][k];
        }
    }
    for (i = 0; i < 8; i++) {
        for (k = 0; k < 4; k++) {
            // Whole bytes, in some cases all close together: the compares then see equal ones and differences of 1.
            tx.tex[i][k] = (float) (few ? 100 + rnd() % 3 : rnd() & 255) / 255.0f;
        }
    }
    depth = frand(0.0f, 0.9f);
    in[FIN_WPOS][2] = depth;
    if (cfg.fog_ratio) {
        float div = cfg.fog_param[1] - depth * 16777216.0f * cfg.fog_param[2];

        in[cfg.fog_pin][0] = (cfg.fog_param[0] - cfg.fog_param[3] * div) / 1e7f;
        in[cfg.fog_pin][1] = div / 1e7f;
        if ((rnd() & 1) && (cfg.fog == FOG_LINEAR || cfg.fog == FOG_EXP || cfg.fog == FOG_EXP2)) {
            // The same from the fog unit.
            float f = in[cfg.fog_pin][0] / in[cfg.fog_pin][1];

            f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
            cfg.fog_ratio = FOG_UNIT;
            in[cfg.fog_pin][0] = in[cfg.fog_pin][1] = 0.0f;
            cfg.fog_pin = FIN_FOGC;
            in[FIN_FOGC][0] = f;
            in[FIN_FOGC][1] = cfg.fog == FOG_LINEAR ? f : exp2f(-8.0f * (cfg.fog == FOG_EXP ? f : f * f));
        }
        in[FIN_WPOS][2] = 0.0f;
    }
    if (cfg.dst_on && rnd() & 1) {
        // A reference at the alpha itself, or 1 beside it.
        cfg.dst_on = 0;
        tev_ref(&cfg, (const float(*)[4]) ras, (const float(*)[4]) tx.tex, depth, ref);
        cfg.dst_on = 1;
        if (ref[3] > 0.01f && ref[3] < 0.99f) {
            cfg.dst_ref = (u8) (floorf(ref[3] * 255.0f + 0.5f) + (float) (rnd() % 3) - 1.0f);
        }
    }
    // Every third drops its pixel where the colour is 0; in half of those it is made so.
    cfg.drop_zero = n % 3 == 0 ? 1 + n % 2 * 3 : 0;
    if (n % 6 == 0) {
        TevStage* st = &cfg.st[cfg.nstages - 1];

        st->col.a = st->col.b = st->col.c = st->col.d = CC_ZERO;
        st->col.op = TO_ADD;
        st->col.dest = 0;
    }
    if (tev_gen(&cfg, &fp) < 0) {
        printf("tev case %d: generation failed (error %d)\n", n, fp.err);
        tev_fail++;
        return;
    }
    words = fp_ucode(&fp, ucode, 8192);
    kept = fp_run(ucode, words, (const float(*)[4]) in, sample, &tx, out, NULL);
    dropped += !kept;
    if (cfg.st[cfg.nstages - 1].col.clamp && kept == (cfg.drop_zero && out[0] + out[1] + out[2] - out[3] * ((float) cfg.drop_zero - 0.5f) / 255.0f <= 0.0f)) {
        printf("tev case %d: %g %g %g %g is %s\n", n, out[0], out[1], out[2], out[3], kept ? "drawn" : "dropped");
        tev_fail++;
        return;
    }
    tev_ref(&cfg, (const float(*)[4]) ras, (const float(*)[4]) tx.tex, depth, ref);
    regs_sum += fp_num_regs(&fp);
    instr_sum += fp.n;
    for (k = 0; k < 4; k++) {
        float e = fabsf(out[k] - ref[k]) / (fabsf(ref[k]) > 1.0f ? fabsf(ref[k]) : 1.0f);

        off_hist[e < 0.0005f ? 0 : e < 0.00196f ? 1 : e < 0.004f ? 2 : e < 0.01f ? 3 : 4]++;
        if (!(e <= tev_tol) && !(k == 3 && tev_tol > 1e-3f &&
                                 edge_alpha(&cfg, (const float(*)[4]) ras, (const float(*)[4]) tx.tex, depth))) {
            if (tev_fail < 10) {
                printf("tev case %d component %d: %g, reference %g (%d stages, fog %d)\n", n, k, out[k], ref[k],
                       cfg.nstages, cfg.fog);
            }
            tev_fail++;
            return;
        }
    }
}

#define ONE_CASES 100000
static int ones, ones_fail, zeros, zeros_fail;

// tev_alpha_one: where it says 1, the reference gives at least 1 for any texel and any varying colour, and where
// tev_alpha_zero says 0, at most 0 with the clear textures' alpha at 0. Whole numbers are
// frequent, as with the game's opaque materials.
static void alpha_one_case(int n)
{
    static const float whole[4] = { 1.0f, 1.0f, 0.0f, 0.5f };
    TevConfig cfg;
    float known[2], ras[2][4], tex[8][4], reg[4], ref[4];
    u32 opaque = rnd() & 1 ? rnd() & 0xFF : 0, clear = rnd() & 0xFF & ~opaque;
    int i, k, tries;

    memset(&cfg, 0, sizeof(cfg));
    cfg.nstages = 1 + rnd() % 3;
    for (i = 0; i < 4; i++) {
        for (k = 0; k < 4; k++) {
            cfg.kval[i][k] = rnd() & 1 ? whole[rnd() % 4] : frand(0.0f, 1.0f);
            cfg.reg[i][k] = rnd() & 1 ? whole[rnd() % 4] : frand(-1.0f, 2.0f);
        }
        reg[i] = cfg.reg[i][3];
    }
    for (i = 0; i < 2; i++) {
        known[i] = rnd() % 3 ? whole[rnd() % 4] : TEV_VARIES;
    }
    for (i = 0; i < cfg.nstages; i++) {
        TevStage* st = &cfg.st[i];
        TevComb* cb = &st->alp;

        cb->a = rnd() & 1 ? CA_ZERO : (u8) (rnd() % 8);
        cb->b = rnd() & 1 ? CA_ZERO : (u8) (rnd() % 8);
        cb->c = rnd() & 1 ? CA_ZERO : (u8) (rnd() % 8);
        cb->d = (u8) (rnd() % 8);
        cb->op = rnd() % 8 == 0 ? (u8) (rnd() % 4) : TO_ADD;
        cb->bias = rnd() % 4 == 0 && cb->op < TO_GT ? (u8) (rnd() % 3) : 0;
        cb->scale = rnd() % 4 == 0 ? (u8) (rnd() % 4) : 0;
        cb->clamp = rnd() & 1;
        cb->dest = rnd() & 1 ? 0 : (u8) (rnd() % 4);
        st->col.d = CC_ZERO;
        st->tex = rnd() & 1 ? (s8) (rnd() % 8) : -1;
        st->ras = (u8) (rnd() % 3);
        for (k = 0; k < 4; k++) {
            st->ras_swap[k] = rnd() % 4 ? (u8) k : (u8) (rnd() % 4);
            st->tex_swap[k] = rnd() % 4 ? (u8) k : (u8) (rnd() % 4);
        }
        st->kasel = (u8) (rnd() % 0x20);
    }
    if (tev_alpha_zero(&cfg, (const float(*)[4]) cfg.kval, reg, known, opaque, clear)) {
        zeros++;
        for (tries = 0; tries < 20; tries++) {
            for (i = 0; i < 8; i++) {
                for (k = 0; k < 4; k++) {
                    tex[i][k] = k != 3 ? frand(0.0f, 1.0f) : (opaque >> i) & 1 ? 1.0f : (clear >> i) & 1 ? 0.0f : frand(0.0f, 1.0f);
                }
            }
            for (i = 0; i < 2; i++) {
                for (k = 0; k < 4; k++) {
                    ras[i][k] = k == 3 && known[i] != TEV_VARIES ? known[i] : frand(0.0f, 1.0f);
                }
            }
            tev_ref(&cfg, (const float(*)[4]) ras, (const float(*)[4]) tex, 0.5f, ref);
            if (ref[3] > 0.0f) {
                if (zeros_fail++ < 5) {
                    printf("alpha zero case %d: the reference gives %g\n", n, ref[3]);
                }
                break;
            }
        }
    }
    if (!tev_alpha_one(&cfg, (const float(*)[4]) cfg.kval, reg, known, opaque)) {
        return;
    }
    ones++;
    for (tries = 0; tries < 20; tries++) {
        for (i = 0; i < 8; i++) {
            for (k = 0; k < 4; k++) {
                tex[i][k] = k == 3 && ((opaque >> i) & 1) ? 1.0f : (float) (rnd() & 255) / 255.0f;
            }
        }
        for (i = 0; i < 2; i++) {
            for (k = 0; k < 4; k++) {
                ras[i][k] = k == 3 && known[i] != TEV_VARIES ? known[i] : frand(0.0f, 1.0f);
            }
        }
        tev_ref(&cfg, (const float(*)[4]) ras, (const float(*)[4]) tex, 0.5f, ref);
        if (ref[3] < 1.0f) {
            if (ones_fail++ < 5) {
                printf("alpha one case %d: the reference gives %g\n", n, ref[3]);
            }
            return;
        }
    }
}

#define CUT_CASES 3000
static int cuts, meshes, cuts_fail;

// The parts that cut_quad gives of a quad hold every point where a filter reads a texel with an alpha, none is in two, and
// each point's texcoord stays the one of the whole quad.
static void cut_case(int n)
{
    static u32 texels[256 * 256];
    static const u32 kinds[3] = { TEX_ARGB8, TEX_AI8, TEX_I8 };
    const u32 w = 4u << rnd() % 7, h = 4u << rnd() % 7, kind = kinds[rnd() % 3], 
              unit = kind == TEX_ARGB8 ? 4 : kind == TEX_AI8 ? 2 : 1;
    const bool swizzled = rnd() & 1;
    const u32 pitch = swizzled ? 0 : (w * unit + 63) & ~63u;
    const u8 wrap[2] = { (u8) (1 + rnd() % 3), (u8) (1 + rnd() % 3) };
    float c[2][2], share, sum = 0;
    u16 cells[CUT_CELLS];
    CutRect r[CUT_RECTS];
    u32 i, k, blobs = rnd() % 4;
    int rects, j, tries;
    static CutMesh m;
    static u8 set[256][256];
    static u32 xs[256], ys[256];

    memset(texels, 0, sizeof(texels));
    memset(set, 0, sizeof(set));
    for (i = 0; i < blobs; i++) {
        const u32 bx = rnd() % w, by = rnd() % h, bw = 1 + rnd() % (w / 3), bh = 1 + rnd() % (h / 3);
        u32 x, y;

        for (y = by; y < by + bh && y < h; y++) {
            for (x = bx; x < bx + bw && x < w; x++) {
                set[y][x] = 1;
            }
        }
    }
    for (i = 0; i < h; i++) {
        for (k = 0; k < w; k++) {
            const u32 lw = (u32) __builtin_ctz(w), lh = (u32) __builtin_ctz(h);
            const u32 at = swizzled ? tex_swizzle(k, i, lw, lh) : i * (pitch / unit) + k;

            if (kind == TEX_ARGB8) {
                texels[at] = set[i][k] ? 0x01000000 : 0x00FFFFFF;
            } else if (kind == TEX_AI8) {
                ((u16*) texels)[at] = set[i][k] ? 0x0100 : 0x00FF;
            } else {
                ((u8*) texels)[at] = set[i][k];
            }
        }
    }
    for (i = 0; i < w || i < h; i++) {
        const u32 lw = (u32) __builtin_ctz(w), lh = (u32) __builtin_ctz(h);

        xs[i] = i >= w ? 0 : swizzled ? tex_swizzle(i, 0, lw, lh) : i;
        ys[i] = i >= h ? 0 : swizzled ? tex_swizzle(0, i, lw, lh) : i * (pitch / unit);
    }
    memset(cells, 0, sizeof(cells));
    tex_cells(cells, texels, kind, xs, ys, 0, 0, w, h, w, h);
    if (!cut_any(cells)) {
        return;
    }
    for (k = 0; k < 2; k++) {
        c[k][0] = rnd() % 3 ? (float) (rnd() % 3) - 1.0f : frand(-1.5f, 1.5f);
        c[k][1] = rnd() % 3 ? (float) (rnd() % 3) - 1.0f : frand(-1.5f, 1.5f);
    }
    rects = cut_quad(cells, wrap, c[0], c[1], frand(0.0f, 1.0f) * frand(0.0f, 1.0f) * 1e6f, r, &share);
    if (rects < 0) {
        return;
    }
    if (cut_mesh(r, rects, true, &m)) {
        // The triangles make up the parts, all turn alike, and none has another's corner inside a side.
        float area = 0;

        for (i = 0; i < m.nidx; i++) {
            const u32 t = i / 3 * 3;
            const float *a = m.at[m.idx[i]], *b = m.at[m.idx[t + (i + 1) % 3]], *o = m.at[m.idx[t + (i + 2) % 3]];

            if (i % 3 == 0) {
                const float two = (b[0] - a[0]) * (o[1] - a[1]) - (o[0] - a[0]) * (b[1] - a[1]);

                area += two < 0 ? 2.0f : two * 0.5f;
            }
            for (k = 0; k < m.nverts && a[1] == b[1]; k++) {
                area += m.at[k][1] == a[1] && (m.at[k][0] - a[0]) * (m.at[k][0] - b[0]) < 0 ? 2.0f : 0.0f;
            }
        }
        meshes++;
        if (fabsf(area - share) > 1e-3f && cuts_fail++ < 5) {
            printf("cut case %d: triangles of %g for %g\n", n, area, share);
        }
    }
    cuts++;
    for (j = 0; j < rects; j++) {
        sum += (r[j].x1 - r[j].x0) * (r[j].y1 - r[j].y0);
    }
    for (tries = 0; tries < 300; tries++) {
        const float f[2] = { frand(0.0f, 0.9999f), frand(0.0f, 0.9999f) };
        int in = 0, a[2], x, y;
        bool seen = false;

        for (j = 0; j < rects; j++) {
            in += f[0] >= r[j].x0 && f[0] < r[j].x1 && f[1] >= r[j].y0 && f[1] < r[j].y1;
        }
        for (k = 0; k < 2; k++) {
            a[k] = (int) floorf((c[k][0] + f[k] * (c[k][1] - c[k][0])) * (float) (k ? h : w) - 0.5f);
        }
        for (y = a[1]; y <= a[1] + 1; y++) {
            for (x = a[0]; x <= a[0] + 1; x++) {
                int at[2] = { x, y };

                for (k = 0; k < 2; k++) {
                    const int size = (int) (k ? h : w);

                    if (wrap[k] == DEV_WRAP_CLAMP) {
                        at[k] = at[k] < 0 ? 0 : at[k] >= size ? size - 1 : at[k];
                    } else if (wrap[k] == DEV_WRAP_REPEAT) {
                        at[k] &= size - 1;
                    } else {
                        at[k] &= 2 * size - 1;
                        at[k] = at[k] < size ? at[k] : 2 * size - 1 - at[k];
                    }
                }
                seen = seen || set[at[1]][at[0]];
            }
        }
        if (in > 1 || (seen && in == 0) || fabsf(sum - share) > 1e-4f || sum > 1.0001f) {
            if (cuts_fail++ < 5) {
                printf("cut case %d: %ux%u, a point in %d parts, seen %d, share %g\n", n, w, h, in, seen, share);
            }
            return;
        }
    }
}

// The menu erase's white Z8 texture, 24-bit carries, and fog with early depth.
// Expected depth uses integer arithmetic, independently of the generated float operations.
static void ztex_case(int n)
{
    static const u32 edges[] = { 0, 1, 255, 256, 65535, 65536, 0xFFFF00, 0xFFFFFF };
    TevConfig cfg;
    Texels tx;
    float in[16][4] = { { 0 } }, ras[2][4] = { { 0.8f, 0.6f, 0.4f, 1 } };
    float out[4], ref[4], got_depth, expected;
    u32 bytes[4], zvalue = 0, bias, window;
    int i, words, mode = n % 24, sample_on = (n / 24) % 2;

    memset(&cfg, 0, sizeof(cfg));
    memset(&tx, 0, sizeof(tx));
    cfg.ztex_op = mode % 2 ? ZT_ADD : ZT_REPLACE;
    cfg.ztex_type = (mode / 2) % 3;
    cfg.early_depth = (mode / 6) % 2;
    cfg.fog = mode / 12 ? FOG_LINEAR : FOG_NONE;
    cfg.fog_ortho = 1;
    cfg.fog_param[0] = 1.0f / 16777216.0f;
    cfg.fog_color[0] = cfg.fog_color[1] = cfg.fog_color[2] = 0.1f;
    cfg.fog_pin = cfg.fog_cin = -1;
    for (i = 0; i < 4; i++) {
        cfg.kin[i] = cfg.rin[i] = -1;
        bytes[i] = (n / 48 < 8) ? 255 : rnd() & 255;
        tx.tex[0][i] = (float) bytes[i] / 255.0f;
        // A swap must not affect the depth texture.
        cfg.st[0].tex_swap[i] = 3 - i;
        cfg.st[0].ras_swap[i] = i;
    }
    cfg.nstages = 1;
    cfg.st[0].tex = sample_on ? 0 : -1;
    cfg.st[0].ras = RAS_COL0;
    cfg.st[0].col.a = cfg.st[0].col.b = cfg.st[0].col.c = CC_ZERO;
    cfg.st[0].col.d = CC_RASC;
    cfg.st[0].alp.a = cfg.st[0].alp.b = cfg.st[0].alp.c = CA_ZERO;
    cfg.st[0].alp.d = CA_RASA;
    cfg.st[0].col.clamp = cfg.st[0].alp.clamp = 1;
    bias = n / 48 < 8 ? edges[n / 48] : rnd() & 0xFFFFFF;
    cfg.ztex_bias = (float) bias;
    window = n / 48 < 8 ? edges[7 - n / 48] : rnd() & 0xFFFFFF;
    in[FIN_WPOS][2] = (float) window / 16777215.0f;
    memcpy(in[FIN_COL0], ras[0], sizeof(ras[0]));
    if (sample_on) {
        zvalue = cfg.ztex_type == ZTT_U8 ? bytes[3] :
                 cfg.ztex_type == ZTT_U16 ? bytes[0] + 256 * bytes[3] :
                 65536 * bytes[0] + 256 * bytes[1] + bytes[2];
    }
    if (cfg.ztex_op == ZT_ADD) {
        zvalue += (u32) floorf(in[FIN_WPOS][2] * 16777215.0f);
    }
    expected = (float) ((zvalue + bias) & 0xFFFFFF) / 16777216.0f;
    if (tev_gen(&cfg, &fp) < 0 || fp.depth != !cfg.early_depth) {
        printf("ztex case %d: generation/export failed (error %d, export %d)\n", n, fp.err, fp.depth);
        ztex_fail++;
        return;
    }
    words = fp_ucode(&fp, ucode, 8192);
    fp_run(ucode, words, (const float(*)[4]) in, sample, &tx, out, &got_depth);
    // The colour reference takes the depth for fog explicitly, including with early depth.
    tev_ref(&cfg, (const float(*)[4]) ras, (const float(*)[4]) tx.tex, expected, ref);
    if (!cfg.early_depth && fabsf(got_depth - expected) > 0.75f / 16777215.0f) {
        if (ztex_fail < 10) {
            printf("ztex case %d: depth %.9g, expected %.9g\n", n, got_depth, expected);
        }
        ztex_fail++;
        return;
    }
    for (i = 0; i < 4; i++) {
        if (!close(out[i], ref[i], 5e-4f)) {
            if (ztex_fail < 10) {
                printf("ztex case %d: colour %d is %g, expected %g\n", n, i, out[i], ref[i]);
            }
            ztex_fail++;
            return;
        }
    }
}

// Indirect texturing: where each stage samples, against Dolphin's integer arithmetic (PixelShaderGen), whose
// texcoords and offsets are whole 1/128 texels rounded down.
#define IND_CASES 20000
static int ind_fail;

typedef struct IndUser {
    u32 bytes[4][4]; // the texel of each indirect stage's unit (4-7)
    float at[4][2];  // where units 0-3 were sampled
} IndUser;

static void ind_sample(void* user, int unit, const float coord[4], float out[4])
{
    IndUser* u = user;
    int k;

    if (unit < 4) {
        u->at[unit][0] = coord[0];
        u->at[unit][1] = coord[1];
    }
    for (k = 0; k < 4; k++) {
        out[k] = unit < 4 ? 0.5f : (float) u->bytes[unit - 4][k] / 255.0f;
    }
}

static void ind_case(int n)
{
    static const int wraps[7] = { 0, 256, 128, 64, 32, 16, 0 };
    TevConfig cfg;
    IndUser user;
    float in[16][4], out[4];
    s32 mtx[3][2][3], prev[2] = { 0, 0 };
    float tol[2] = { 0, 0 };
    int exp[3], i, k, j, words, slot = 2;

    memset(&cfg, 0, sizeof(cfg));
    memset(in, 0, sizeof(in));
    memset(&user, 0, sizeof(user));
    cfg.nstages = 1 + rnd() % 4;
    cfg.fog_pin = cfg.fog_cin = -1;
    for (i = 0; i < 4; i++) {
        cfg.kin[i] = cfg.rin[i] = -1;
        cfg.ind[i].tex = (u8) (4 + i);
        cfg.ind[i].texcoord = (u8) (rnd() & 1);
        cfg.ind[i].proj = cfg.ind[i].texcoord;
        cfg.ind[i].scale[0] = cfg.ind[i].scale[1] = 0.25f;
        for (k = 0; k < 4; k++) {
            user.bytes[i][k] = rnd() & 255;
        }
    }
    // Texcoord 1 is projective.
    for (i = 0; i < 2; i++) {
        float q = i ? 2.0f : 1.0f;

        in[FIN_TC0 + i][0] = frand(-3.0f, 3.0f) * q;
        in[FIN_TC0 + i][1] = frand(-3.0f, 3.0f) * q;
        in[FIN_TC0 + i][3] = q;
    }
    for (i = 0; i < 3; i++) {
        exp[i] = 12 + (int) (rnd() % 8);
        for (k = 0; k < 2; k++) {
            cfg.min[i][k] = -1;
            for (j = 0; j < 3; j++) {
                mtx[i][k][j] = (s32) (rnd() % 2048) - 1024;
                cfg.mval[i][k][j] = ldexpf((float) mtx[i][k][j], exp[i] - 27);
            }
            if (rnd() & 1) {
                cfg.min[i][k] = (s8) (FIN_TC0 + slot);
                memcpy(in[FIN_TC0 + slot++], cfg.mval[i][k], 16);
            }
        }
    }
    for (i = 0; i < cfg.nstages; i++) {
        TevStage* st = &cfg.st[i];

        st->tex = (s8) i;
        st->texcoord = (u8) (rnd() & 1);
        st->proj = st->texcoord;
        // Every texel counts, or its lookup would go.
        st->col.a = CC_TEXC;
        st->col.b = st->col.c = CC_ZERO;
        st->col.d = i > 0 ? CC_CPREV : CC_ZERO;
        st->alp.a = st->alp.b = st->alp.c = st->alp.d = CA_ZERO;
        st->ind = (u8) (1 + rnd() % 4);
        st->ind_fmt = (u8) (rnd() & 3);
        st->ind_bias = (u8) (rnd() & 7);
        st->ind_mtx = (u8) (rnd() & 3);
        st->ind_wrap[0] = (u8) (rnd() % 7);
        st->ind_wrap[1] = (u8) (rnd() % 7);
        st->ind_prev = i > 0 && rnd() % 3 == 0;
        st->ind_size[0] = (float) (8 << (rnd() % 6));
        st->ind_size[1] = (float) (8 << (rnd() % 6));
        st->ind_inv[0] = 1.0f / 64.0f;
        st->ind_inv[1] = 1.0f / 32.0f;
        if (rnd() % 3 != 0) {
            // As most stages of the games: the short way of gen_indirect_short, with a matrix that only scales in half of them.
            st->texcoord = st->proj = st->ind_fmt = st->ind_wrap[0] = st->ind_wrap[1] = st->ind_prev = 0;
            st->ind_mtx = (u8) (1 + rnd() % 3);
            st->ind_inv[0] = 1.0f / st->ind_size[0];
            st->ind_inv[1] = 1.0f / st->ind_size[1];
            cfg.ind[st->ind - 1].texcoord = cfg.ind[st->ind - 1].proj = 0;
            if (rnd() & 1) {
                cfg.ind[st->ind - 1].scale[0] = cfg.ind[st->ind - 1].scale[1] = 1.0f;
            }
            if (rnd() & 1) {
                for (k = 0; k < 2; k++) {
                    int keep = (int) (rnd() % 3);

                    for (j = 0; j < 3; j++) {
                        if (j != keep) {
                            mtx[st->ind_mtx - 1][k][j] = 0;
                            cfg.mval[st->ind_mtx - 1][k][j] = 0.0f;
                        }
                    }
                    if (cfg.min[st->ind_mtx - 1][k] >= 0) {
                        memcpy(in[cfg.min[st->ind_mtx - 1][k]], cfg.mval[st->ind_mtx - 1][k], 16);
                    }
                }
            }
        }
    }
    if (tev_gen(&cfg, &fp) < 0) {
        printf("ind case %d: generation failed (error %d)\n", n, fp.err);
        ind_fail++;
        return;
    }
    words = fp_ucode(&fp, ucode, 8192);
    fp_run(ucode, words, (const float(*)[4]) in, ind_sample, &user, out, NULL);
    for (i = 0; i < cfg.nstages; i++) {
        const TevStage* st = &cfg.st[i];

        for (k = 0; k < 2; k++) {
            const float* tc = in[FIN_TC0 + st->texcoord];
            s32 uv = (s32) floorf(tc[k] / tc[3] * st->ind_size[k] * 128.0f), off = 0, size = wraps[st->ind_wrap[k]] * 128;
            float got = user.at[i][k] / st->ind_inv[k], d, around;

            if (st->ind_mtx != 0) {
                static const u32 masks[4] = { 255, 31, 15, 7 };
                const u32* b = user.bytes[st->ind - 1];
                int m = st->ind_mtx - 1, shift = 17 - exp[m];

                for (j = 0; j < 3; j++) {
                    s32 v = (s32) (b[3 - j] & masks[st->ind_fmt]);

                    if ((st->ind_bias >> j) & 1) {
                        v += st->ind_fmt == ITF_8 ? -128 : 1;
                    }
                    off += mtx[m][k][j] * v;
                }
                off >>= 3;
                off = shift >= 0 ? off >> shift : off << -shift;
            }
            if (st->ind_wrap[k] == ITW_0) {
                uv = 0;
            } else if (size != 0) {
                uv &= size - 1;
            }
            prev[k] = uv + off + (st->ind_prev ? prev[k] : 0);
            // The roundings of a stage: its shift scales one of them up to 4 times. They add up along the stages.
            tol[k] = 6.2f / 128.0f + (st->ind_prev ? tol[k] : 0.0f);
            d = fabsf(got - (float) prev[k] / 128.0f);
            // A coordinate a hair from a wrap's edge may land on either side of it.
            around = size != 0 ? fabsf(d - (float) size / 128.0f) : d;
            if (d > tol[k] && around > tol[k]) {
                if (ind_fail < 10) {
                    printf("ind case %d stage %d coordinate %d: %g texels, expected %g\n", n, i, k, got,
                           (float) prev[k] / 128.0f);
                }
                ind_fail++;
                return;
            }
        }
    }
}

int main(void)
{
    int i, mode;

    vp_set_text(false);
    fp_set_text(false);
    for (i = 0; i < XF_CASES + XF_EMBOSS_CASES; i++) {
        xf_case(i);
    }
    for (mode = 0; mode < 2; mode++) {
        fp_set_half(mode);
        tev_tol = mode ? 0.02f : 1e-3f;
        regs_sum = instr_sum = 0;
        memset(off_hist, 0, sizeof(off_hist));
        for (i = 0; i < TEV_CASES; i++) {
            tev_case(i);
        }
        printf("%s registers: %.2f of them, %.2f instructions; off by less than .0005 %d, half a step %d, a step %d, "
               ".01 %d, more %d\n", mode ? "half" : "full", (double) regs_sum / TEV_CASES,
               (double) instr_sum / TEV_CASES, off_hist[0], off_hist[1], off_hist[2], off_hist[3], off_hist[4]);
    }
    for (i = 0; i < ONE_CASES; i++) {
        alpha_one_case(i);
    }
    for (i = 0; i < CUT_CASES; i++) {
        cut_case(i);
    }
    for (i = 0; i < ZTEX_CASES; i++) {
        ztex_case(i);
    }
    for (i = 0; i < IND_CASES; i++) {
        ind_case(i);
    }
    printf("XF: %d of %d cases match; TEV: %d of %d cases match\n", XF_CASES + XF_EMBOSS_CASES - xf_fail,
           XF_CASES + XF_EMBOSS_CASES, 2 * TEV_CASES - tev_fail, 2 * TEV_CASES);
    printf("Z textures: %d of %d cases match\n", ZTEX_CASES - ztex_fail, ZTEX_CASES);
    printf("Indirect textures: %d of %d cases match\n", IND_CASES - ind_fail, IND_CASES);
    printf("Alpha 1: %d of %d cases, %d wrong\n", ones, ONE_CASES, ones_fail);
    printf("Alpha 0: %d of %d cases, %d wrong\n", zeros, ONE_CASES, zeros_fail);
    printf("Quads cut: %d of %d cases, %d as triangles, %d wrong\n", cuts, CUT_CASES, meshes, cuts_fail);
    return ones_fail || ones == 0 || zeros_fail || zeros < 1000 || cuts_fail || meshes < 1000 || xf_fail || tev_fail || dropped < 1000 || ztex_fail || ind_fail;
}
