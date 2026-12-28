// Copyright 2026 Dolphin Emulator Project
// Licensed under GPLv2+; refer to the license.txt file included.

#include "fpgen.h"

#include <stdio.h>
#include <string.h>

static char s_body[FP_TEXT - 2048];
static int s_blen;
static bool s_text = true;

void fp_set_text(bool on)
{
    s_text = on;
}

void fp_init(FpProg* p)
{
    memset(p, 0, sizeof(*p));
    s_blen = 0;
    s_body[0] = 0;
}

int fp_const(FpProg* p, float x, float y, float z, float w)
{
    int i;

    for (i = 0; i < p->nc; i++) {
        if (p->c[i][0] == x && p->c[i][1] == y && p->c[i][2] == z && p->c[i][3] == w) {
            return i;
        }
    }
    if (p->nc >= FP_MAXC) {
        p->err = 1;
        return 0;
    }
    p->c[p->nc][0] = x;
    p->c[p->nc][1] = y;
    p->c[p->nc][2] = z;
    p->c[p->nc][3] = w;
    return p->nc++;
}

static FpSrc make(int type, int index, const char* swz)
{
    static const char k[] = "xyzw";
    FpSrc s;
    int i;

    s.type = (u8) type;
    s.index = (u8) index;
    s.neg = 0;
    for (i = 0; i < 4; i++) {
        char ch = swz && swz[0] ? swz[swz[1] ? i : 0] : k[i];
        s.swz[i] = (u8) (strchr(k, ch) - k);
    }
    return s;
}

FpSrc fp_t(int reg, const char* swz)
{
    return make(FS_TEMP, reg, swz);
}

FpSrc fp_in(int id, const char* swz)
{
    return make(FS_INPUT, id, swz);
}

FpSrc fp_c(int id, const char* swz)
{
    return make(FS_CONST, id, swz);
}

FpSrc fp_neg(FpSrc s)
{
    s.neg ^= 1;
    return s;
}

static bool identity(const FpSrc* s)
{
    return s->swz[0] == 0 && s->swz[1] == 1 && s->swz[2] == 2 && s->swz[3] == 3;
}

static void put(const char* line)
{
    s_blen += snprintf(s_body + s_blen, sizeof(s_body) - s_blen, "%s", line);
}

static void src_text(char* buf, int size, const FpSrc* s)
{
    char sw[8] = "";
    const char* neg = s->neg ? "-" : "";
    int i;

    if (!identity(s)) {
        sw[0] = '.';
        for (i = 0; i < 4; i++) {
            sw[1 + i] = "xyzw"[s->swz[i]];
        }
        sw[5] = 0;
    }
    if (s->type == FS_TEMP) {
        snprintf(buf, size, "%sR%d%s", neg, s->index, sw);
    } else if (s->type == FS_CONST) {
        snprintf(buf, size, "%sc[%d]%s", neg, s->index, sw);
    } else if (s->index == FIN_WPOS) {
        snprintf(buf, size, "%sfragment.position%s", neg, sw);
    } else if (s->index == FIN_COL0) {
        snprintf(buf, size, "%sfragment.color.primary%s", neg, sw);
    } else if (s->index == FIN_COL1) {
        snprintf(buf, size, "%sfragment.color.secondary%s", neg, sw);
    } else if (s->index == FIN_FOGC) {
        snprintf(buf, size, "%sfragment.fogcoord%s", neg, sw);
    } else {
        snprintf(buf, size, "%sfragment.texcoord[%d]%s", neg, s->index - FIN_TC0, sw);
    }
}

static u32 src_bits(FpProg* p, const FpSrc* s)
{
    u32 b = (u32) s->type;

    if (s->type == FS_TEMP) {
        b |= (u32) s->index << 2;
        if (s->index > p->max_temp) {
            p->max_temp = s->index;
        }
    }
    b |= (u32) (s->swz[0] | s->swz[1] << 2 | s->swz[2] << 4 | s->swz[3] << 6) << 9;
    if (s->neg) {
        b |= 1u << 17;
    }
    return b;
}

// Texcoord reads that need more than s and t: the header asks the RSX to interpolate them all.
static bool wide_read(const FpSrc* s)
{
    int i;

    for (i = 0; i < 4; i++) {
        if (s->swz[i] > 1) {
            return true;
        }
    }
    return false;
}

static void emit(FpProg* p, int op, int dst, int mask, bool sat, const FpSrc* src, int nsrc, int unit)
{
    static const FpSrc none = { FS_TEMP, 0, { 0, 1, 2, 3 }, 0 };
    int input = -1, konst = -1, i;
    bool tc = false;
    u32* w;

    if (p->n >= FP_MAXI) {
        p->err = 2;
        return;
    }
    w = p->w[p->n];
    w[0] = (u32) op << 24 | (u32) mask << 9 | (u32) (dst == FP_OUT ? 0 : dst) << 1 | (sat ? 1u : 0u) << 31;
    if (dst != FP_OUT && dst > p->max_temp) {
        p->max_temp = dst;
    }
    for (i = 0; i < 3; i++) {
        const FpSrc* s = i < nsrc ? &src[i] : &none;

        if (s->type == FS_INPUT) {
            // One interpolated input per instruction.
            if (input >= 0 && input != s->index) {
                p->err = 3;
            }
            input = s->index;
            if (s->index >= FIN_TC0) {
                tc = true;
                // The header enables interpolation per texcoord, also for one only read by arithmetic.
                p->texcoords |= (u16) (1u << (s->index - FIN_TC0));
                if (wide_read(s)) {
                    p->texcoords4 |= (u16) (1u << (s->index - FIN_TC0));
                }
            }
        }
        if (s->type == FS_CONST) {
            // One inline constant per instruction.
            if (konst >= 0 && konst != s->index) {
                p->err = 4;
            }
            konst = s->index;
        }
        w[1 + i] = src_bits(p, s);
    }
    if (input >= 0) {
        w[0] |= (u32) input << 13;
    }
    if (op == FOP_TEX || op == FOP_TXP) {
        w[0] |= (u32) unit << 17;
    }
    // Condition TR, identity condition swizzle.
    w[1] |= 7u << 18 | 0xE4u << 21;
    if (tc) {
        w[3] |= 0x7FCu << 19;
    }
    p->kc[p->n] = konst;
    p->n++;
}

static const char* op_name(int op)
{
    switch (op) {
    case FOP_MOV:
        return "MOVR";
    case FOP_MUL:
        return "MULR";
    case FOP_ADD:
        return "ADDR";
    case FOP_MAD:
        return "MADR";
    case FOP_DP3:
        return "DP3R";
    case FOP_DP4:
        return "DP4R";
    case FOP_MIN:
        return "MINR";
    case FOP_MAX:
        return "MAXR";
    case FOP_SLT:
        return "SLTR";
    case FOP_SGE:
        return "SGER";
    case FOP_FRC:
        return "FRCR";
    case FOP_FLR:
        return "FLRR";
    case FOP_RCP:
        return "RCPR";
    case FOP_EX2:
        return "EX2R";
    case FOP_LG2:
        return "LG2R";
    default:
        return "?";
    }
}

static int num_sources(int op)
{
    switch (op) {
    case FOP_MOV:
    case FOP_FRC:
    case FOP_FLR:
    case FOP_RCP:
    case FOP_EX2:
    case FOP_LG2:
        return 1;
    case FOP_MAD:
        return 3;
    default:
        return 2;
    }
}

void fp_op(FpProg* p, int op, int dst, int mask, bool sat, FpSrc a, FpSrc b, FpSrc c)
{
    FpSrc s[3];
    int nsrc = num_sources(op), len, i;
    char line[256], t[64], m[8] = "";

    s[0] = a;
    s[1] = b;
    s[2] = c;
    emit(p, op, dst, mask, sat, s, nsrc, 0);
    if (!s_text) {
        return;
    }
    if (mask != 0xF) {
        int k = 0;

        m[k++] = '.';
        for (i = 0; i < 4; i++) {
            if (mask & (1 << i)) {
                m[k++] = "xyzw"[i];
            }
        }
        m[k] = 0;
    }
    len = snprintf(line, sizeof(line), "%s%s ", op_name(op), sat ? "_SAT" : "");
    if (dst == FP_OUT) {
        len += snprintf(line + len, sizeof(line) - len, "oCol%s", m);
    } else {
        len += snprintf(line + len, sizeof(line) - len, "R%d%s", dst, m);
    }
    for (i = 0; i < nsrc; i++) {
        src_text(t, sizeof(t), &s[i]);
        len += snprintf(line + len, sizeof(line) - len, ", %s", t);
    }
    snprintf(line + len, sizeof(line) - len, ";\n");
    put(line);
}

static void tex_op(FpProg* p, int op, int dst, int texcoord, int unit)
{
    FpSrc s = fp_in(FIN_TC0 + texcoord, NULL);
    char line[96];

    emit(p, op, dst, 0xF, false, &s, 1, unit);
    p->texcoords |= (u16) (1u << texcoord);
    if (op == FOP_TXP) {
        p->texcoords4 |= (u16) (1u << texcoord);
    }
    if (!s_text) {
        return;
    }
    snprintf(line, sizeof(line), "%s R%d, fragment.texcoord[%d], texture[%d], 2D;\n", op == FOP_TXP ? "TXP" : "TEX",
             dst, texcoord, unit);
    put(line);
}

void fp_tex(FpProg* p, int dst, int texcoord, int unit)
{
    tex_op(p, FOP_TEX, dst, texcoord, unit);
}

void fp_txp(FpProg* p, int dst, int texcoord, int unit)
{
    tex_op(p, FOP_TXP, dst, texcoord, unit);
}

void fp_tex_t(FpProg* p, int dst, int src, int unit)
{
    FpSrc s = fp_t(src, NULL);
    char line[96];

    emit(p, FOP_TEX, dst, 0xF, false, &s, 1, unit);
    if (!s_text) {
        return;
    }
    snprintf(line, sizeof(line), "TEX R%d, R%d, texture[%d], 2D;\n", dst, src, unit);
    put(line);
}

// ---- Register compaction (Dusklight PS3) ------------------------------------------------------------------------
// The TEV generator gives every role its own temp (PREV R1, REG0-2 R2-R4, the texel R5, inputs a-d R6-R9, fog, ...),
// so most programs use 10 or more full-precision registers. The RSX keeps fewer fragments in flight the more
// registers a program uses, so the count bounds fill rate. This pass renames each register's live ranges onto the
// fewest physical registers, from liveness on the straight-line ucode. Temps marked in FpProg.half take half
// registers, two to a full one. Nothing is renamed in a program that exports depth (R1.z).

unsigned fp_stats_programs, fp_stats_regs_before, fp_stats_regs_after;
static bool s_compact = true;
static int half_mode = 1;

void fp_set_half(int mode)
{
    half_mode = mode;
}

void fp_set_compaction(bool on)
{
    s_compact = on;
}

static int op_sources(u32 w0)
{
    int op = (int) ((w0 >> 24) & 0x3F);

    if (op == FOP_TEX || op == FOP_TXP) {
        return 1;
    }
    return num_sources(op);
}

#define FP_REGS 64
#define FP_MAXSEG (FP_MAXI * 2)

unsigned fp_stats_skipped;

// ---- Copy propagation (Dusklight PS3) ----------------------------------------------------------------------------
// The TEV generator copies each combiner input into a temp (MOV) before the combiner reads it. A full, unsaturated
// MOV whose source is an input, a constant or an unchanged temp can be read directly instead: each reader takes the
// MOV's source with the swizzles composed and the signs combined, as long as the instruction keeps the NV40 rules
// (one interpolated input, one inline constant). A MOV left with no reader before its register is written again in
// full is removed.

unsigned fp_stats_instr_before, fp_stats_instr_after;
static bool s_propagate = true;

void fp_set_propagation(bool on)
{
    s_propagate = on;
}

static u32 lanes_read(const u32* w, int k);
static int instr_input(const u32* w, int ns)
{
    int j;

    for (j = 0; j < ns; j++) {
        if ((w[1 + j] & 3) == FS_INPUT) {
            return (int) ((w[0] >> 13) & 0xF);
        }
    }
    return -1;
}

static void remove_instr(FpProg* p, int i)
{
    memmove(&p->w[i], &p->w[i + 1], sizeof(p->w[0]) * (size_t) (p->n - i - 1));
    memmove(&p->kc[i], &p->kc[i + 1], sizeof(p->kc[0]) * (size_t) (p->n - i - 1));
    p->n--;
}

// Where a temp's lane came from, when an unsaturated MOV wrote it: the MOV, and the source lane it copied. A
// provenance whose source temp was written since stays, marked stale: readers of it can no longer read the source
// directly, but they still need the MOV.
static u32 lanes_read(const u32* w, int k);

typedef struct Prov {
    s16 mov; // instruction index, -1: not from a MOV
    u8 type, index, neg, lane;
    bool fresh;
} Prov;

static void propagate(FpProg* p)
{
    static Prov prov[64][4];
    static bool needed[FP_MAXI], is_mov[FP_MAXI];
    int i, j, k, r, c;

    for (r = 0; r < 64; r++) {
        for (c = 0; c < 4; c++) {
            prov[r][c].mov = -1;
        }
    }
    for (i = 0; i < p->n; i++) {
        u32* w = p->w[i];
        int op = (int) ((w[0] >> 24) & 0x3F), ns = op_sources(w[0]), dst = (int) ((w[0] >> 1) & 0x3F);
        int mask = (int) ((w[0] >> 9) & 0xF);
        bool tex = op == FOP_TEX || op == FOP_TXP;
        int input = instr_input(w, ns), konst = p->kc[i];
        u32 msrc;

        needed[i] = true;
        is_mov[i] = false;
        // Rewrite each temp source whose read lanes all come, fresh, from one MOV source.
        for (k = 0; k < ns; k++) {
            u32 sb = w[1 + k], lanes, swz, nswz = 0;
            int rr = (int) ((sb >> 2) & 0x3F), first = -1, stype, sindex, sneg;
            bool ok = true;

            if ((sb & 3) != FS_TEMP || rr == 0) {
                continue;
            }
            lanes = lanes_read(w, k);
            swz = (sb >> 9) & 0xFF;
            for (c = 0; c < 4; c++) {
                const Prov* pv = &prov[rr][(swz >> (2 * c)) & 3];

                if (!((lanes >> ((swz >> (2 * c)) & 3)) & 1)) {
                    continue;
                }
                if (pv->mov < 0) {
                    ok = false;
                } else if (first < 0) {
                    first = c;
                } else {
                    const Prov* f = &prov[rr][(swz >> (2 * first)) & 3];

                    if (pv->type != f->type || pv->index != f->index || pv->neg != f->neg) {
                        ok = false;
                    }
                }
                if (pv->mov >= 0 && !pv->fresh) {
                    ok = false;
                }
            }
            if (first < 0) {
                continue; // no lane read comes from a MOV
            }
            {
                const Prov* f = &prov[rr][(swz >> (2 * first)) & 3];

                stype = f->type;
                sindex = f->index;
                sneg = f->neg;
            }
            if (ok && tex) {
                ok = false;
            }
            if (ok && stype == FS_INPUT && input >= 0 && input != sindex) {
                ok = false;
            }
            if (ok && stype == FS_CONST && konst >= 0 && konst != sindex) {
                ok = false;
            }
            if (!ok) {
                // These lanes are read as they are: the MOVs that wrote them stay.
                for (c = 0; c < 4; c++) {
                    const Prov* pv = &prov[rr][(swz >> (2 * c)) & 3];

                    if (((lanes >> ((swz >> (2 * c)) & 3)) & 1) && pv->mov >= 0) {
                        needed[pv->mov] = true;
                        is_mov[pv->mov] = false;
                    }
                }
                continue;
            }
            for (c = 0; c < 4; c++) {
                const Prov* pv = &prov[rr][(swz >> (2 * c)) & 3];

                nswz |= (u32) (pv->mov >= 0 ? pv->lane : 0) << (2 * c);
            }
            w[1 + k] = (u32) stype | (stype == FS_TEMP ? (u32) sindex << 2 : 0) | nswz << 9 |
                       ((((sb >> 17) & 1) ^ (u32) sneg) << 17) |
                       (sb & ~((0x3Fu << 2) | (0xFFu << 9) | (1u << 17) | 3u));
            if (stype == FS_INPUT) {
                input = sindex;
                w[0] = (w[0] & ~(0xFu << 13)) | (u32) sindex << 13;
                if (sindex >= FIN_TC0) {
                    w[3] |= 0x7FCu << 19;
                }
            } else if (stype == FS_CONST) {
                konst = sindex;
                p->kc[i] = sindex;
            }
        }
        // The MOV's source as it now reads (after the rewrite above): a chain of MOVs points at the first source.
        msrc = w[1];
        if (dst == 0) {
            continue;
        }
        // The write: the lanes written lose their old provenance; provenances copied from this temp go stale.
        for (r = 0; r < 64; r++) {
            for (c = 0; c < 4; c++) {
                if (prov[r][c].mov >= 0 && prov[r][c].type == FS_TEMP && prov[r][c].index == dst) {
                    prov[r][c].fresh = false;
                }
            }
        }
        for (c = 0; c < 4; c++) {
            if (mask & (1 << c)) {
                prov[dst][c].mov = -1;
            }
        }
        // An unsaturated MOV from something other than its own register records where each lane came from.
        if (op == FOP_MOV && !(w[0] >> 31) && !((w[2] >> 28) & 7) && !(p->depth && dst == 1) &&
            !((msrc & 3) == FS_TEMP && (int) ((msrc >> 2) & 0x3F) == dst)) {
            u32 sswz = (msrc >> 9) & 0xFF;
            int stype = (int) (msrc & 3);
            int sindex = stype == FS_TEMP ? (int) ((msrc >> 2) & 0x3F)
                         : stype == FS_INPUT ? (int) ((w[0] >> 13) & 0xF) : p->kc[i];

            for (c = 0; c < 4; c++) {
                if (mask & (1 << c)) {
                    Prov* pv = &prov[dst][c];

                    pv->mov = (s16) i;
                    pv->type = (u8) stype;
                    pv->index = (u8) sindex;
                    pv->neg = (u8) ((msrc >> 17) & 1);
                    pv->lane = (u8) ((sswz >> (2 * c)) & 3);
                    pv->fresh = true;
                }
            }
            needed[i] = false;
            is_mov[i] = true;
        }
    }
    // MOVs nothing reads directly any more go. Walking back keeps the indices of the ones before valid.
    for (i = p->n - 1; i >= 0; i--) {
        if (is_mov[i] && !needed[i]) {
            remove_instr(p, i);
        }
    }
    (void) j;
}

// ---- Peephole passes (Dusklight PS3) -----------------------------------------------------------------------------
static bool s_peephole = true;
unsigned fp_stats_merged, fp_stats_fetches, fp_stats_dead, fp_stats_scaled;

void fp_set_peephole(bool on)
{
    s_peephole = on;
}

bool fp_scale_last(FpProg* p, int src, int dst, int mask, float scale, bool sat)
{
    u32* w, bits = scale == 1.0f ? 0 : scale == 2.0f ? 1 : scale == 4.0f ? 2 : scale == 8.0f ? 3 : scale == 0.5f ? 5 : 8;

    if (!s_peephole || s_text || p->err || p->n == 0 || bits == 8) {
        return false;
    }
    w = p->w[p->n - 1];
    if (((w[0] >> 1) & 0x3F) != (u32) src || ((w[0] >> 9) & 0xF) != (u32) mask || w[0] >> 31 || ((w[2] >> 28) & 7)) {
        return false;
    }
    w[0] = (w[0] & ~(0x3Fu << 1)) | (u32) dst << 1 | (sat ? 1u : 0u) << 31;
    w[2] |= bits << 28;
    if (dst > p->max_temp) {
        p->max_temp = dst;
    }
    fp_stats_scaled++;
    return true;
}

static int op_of(const u32* w)
{
    return (int) ((w[0] >> 24) & 0x3F);
}
static int dst_of(const u32* w)
{
    return (int) ((w[0] >> 1) & 0x3F);
}
static u32 mask_of(const u32* w)
{
    return (w[0] >> 9) & 0xF;
}

// Each lane of the result comes from the same lanes of the (swizzled) sources.
static bool lanewise(int op)
{
    return (op >= FOP_MOV && op <= FOP_MAD) || (op >= FOP_MIN && op <= FOP_SGE) || op == FOP_FRC || op == FOP_FLR;
}

// The lanes of temp r the instruction reads.
static u32 reads_of(const u32* w, int r)
{
    int ns = op_sources(w[0]), k;
    u32 lanes = 0;

    for (k = 0; k < ns; k++) {
        if ((w[1 + k] & 3) == FS_TEMP && (int) ((w[1 + k] >> 2) & 0x3F) == r) {
            lanes |= lanes_read(w, k);
        }
    }
    return lanes;
}
static u32 writes_of(const u32* w, int r)
{
    return dst_of(w) == r ? mask_of(w) : 0;
}

// The result of b does not change when a runs after it instead of before it, nor the other way round.
static bool independent(const u32* a, const u32* b)
{
    return !(reads_of(b, dst_of(a)) & mask_of(a)) && !(reads_of(a, dst_of(b)) & mask_of(b)) &&
           !(writes_of(a, dst_of(b)) & mask_of(b));
}

// a and b, the same operation on different lanes of one register, as one instruction in out. swap: b's first two
// sources change places.
static bool merged(FpProg* p, int ia, int ib, bool swap, u32 out[4], int* konst)
{
    const u32 *a = p->w[ia], *b = p->w[ib];
    u32 ma = mask_of(a), mb = mask_of(b);
    int ns = op_sources(a[0]), input = -1, kslot = -1, s, c;
    bool new_const = false;

    memcpy(out, a, 16);
    out[0] |= mb << 9;
    *konst = p->kc[ia] >= 0 ? p->kc[ia] : p->kc[ib];
    for (s = 0; s < ns; s++) {
        u32 x = a[1 + s], y = b[1 + (swap && s < 2 ? 1 - s : s)], swz = 0;

        if ((x & 3) != (y & 3) || ((x ^ y) >> 17 & 1) || ((x & 3) == FS_TEMP && ((x ^ y) >> 2 & 0x3F))) {
            return false;
        }
        for (c = 0; c < 4; c++) {
            swz |= (((mb >> c) & 1 ? y : x) >> (9 + 2 * c) & 3) << (2 * c);
        }
        if ((x & 3) == FS_INPUT) {
            int ix = (int) (a[0] >> 13 & 0xF), iy = (int) (b[0] >> 13 & 0xF);

            if (ix != iy || (input >= 0 && input != ix)) {
                return false;
            }
            input = ix;
        }
        if ((x & 3) == FS_CONST) {
            new_const |= kslot < 0 && p->kc[ia] != p->kc[ib];
            if (kslot >= 0 && p->kc[ia] != p->kc[ib]) {
                return false; // two reads of constants that differ
            }
            kslot = s;
            if (new_const) {
                float v[4] = { 0, 0, 0, 0 };

                for (c = 0; c < 4; c++) {
                    if ((ma >> c) & 1) {
                        v[c] = p->c[p->kc[ia]][x >> (9 + 2 * c) & 3];
                    } else if ((mb >> c) & 1) {
                        v[c] = p->c[p->kc[ib]][y >> (9 + 2 * c) & 3];
                    }
                }
                *konst = fp_const(p, v[0], v[1], v[2], v[3]);
                swz = 0xE4;
            }
        }
        out[1 + s] = (x & ~(0xFFu << 9)) | swz << 9;
    }
    // Interpolated inputs: the header's and the fetch's flags of either.
    out[3] |= (a[3] | b[3]) & (0x7FCu << 19);
    return !p->err;
}

static void peephole(FpProg* p)
{
    int i, j, k, swap;

    // A texture fetched again, where the first fetch is still in place.
    for (i = 0; i < p->n; i++) {
        const u32* w = p->w[i];

        if ((op_of(w) != FOP_TEX && op_of(w) != FOP_TXP) || (w[1] & 3) != FS_INPUT) {
            continue;
        }
        for (j = i - 1; j >= 0; j--) {
            if (memcmp(p->w[j], w, 16) == 0) {
                remove_instr(p, i--);
                fp_stats_fetches++;
                break;
            }
            if (writes_of(p->w[j], dst_of(w))) {
                break;
            }
        }
    }
    // The same operation on the colour and on the alpha.
    for (i = 0; i < p->n; i++) {
        for (j = i + 1; j < p->n && j < i + 10; j++) {
            const u32 *a = p->w[i], *b = p->w[j];
            u32 out[4];
            int op = op_of(a), konst = -1;
            bool up = true, down = true;

            // All but the input and the mask; the result's scale.
            if (!lanewise(op) || ((a[0] ^ b[0]) & ~(0xFu << 13 | 0xFu << 9)) || ((a[2] ^ b[2]) >> 28 & 7) ||
                (mask_of(a) & mask_of(b)) || (reads_of(b, dst_of(a)) & mask_of(a))) {
                continue;
            }
            for (k = i + 1; k < j; k++) {
                up = up && independent(p->w[k], b);
                down = down && independent(a, p->w[k]);
            }
            // At i, b writes after a has read; at j, a would write after b has read: both read the old lanes.
            if (!up && !(down && !(reads_of(a, dst_of(b)) & mask_of(b)))) {
                continue;
            }
            for (swap = 0; swap <= (op == FOP_MUL || op == FOP_ADD || op == FOP_MAD ? 1 : 0); swap++) {
                if (merged(p, i, j, swap != 0, out, &konst)) {
                    const int at = up ? i : j;

                    memcpy(p->w[at], out, 16);
                    p->kc[at] = konst;
                    remove_instr(p, up ? j : i);
                    fp_stats_merged++;
                    j = i; // again from the new instruction
                    break;
                }
            }
            if (p->n <= i + 1) {
                break;
            }
        }
    }
    // Results nobody reads.
    for (i = p->n - 1; i >= 0; i--) {
        int r = dst_of(p->w[i]);
        u32 left = mask_of(p->w[i]);

        if (r == 0 || (p->depth && r == 1)) {
            continue;
        }
        for (j = i + 1; j < p->n && left != 0; j++) {
            if (reads_of(p->w[j], r) & left) {
                break;
            }
            left &= ~writes_of(p->w[j], r);
        }
        if (j >= p->n || left == 0) {
            remove_instr(p, i);
            fp_stats_dead++;
        }
    }
}

// The lanes (bit per x y z w) of temp source k that instruction w reads: componentwise ops read the swizzled lanes
// of the lanes they write; dot products, texture fetches and scalar ops read the same lanes whatever they write.
static u32 lanes_read(const u32* w, int k)
{
    int op = (int) ((w[0] >> 24) & 0x3F), mask = (int) ((w[0] >> 9) & 0xF), c;
    u32 swz = (w[1 + k] >> 9) & 0xFF, lanes = 0;
    // Of the swizzled source: three lanes, four or the first, whatever the instruction writes. (Four for each of these
    // left a program with a DP3 of three written lanes at its 15 registers.)
    const int fixed = op == FOP_DP3 ? 0x7 : op == FOP_DP4 ? 0xF : op == FOP_RCP || op == FOP_EX2 || op == FOP_LG2 ? 1 : 0;
    // Dusklight PS3: every texture is 2D: a fetch reads s and t of its coordinate, and q when it projects. (Counted as
    // all four, a coordinate made in a temp with only s and t written stopped the register compaction: the indirect
    // programs kept 20 registers.)
    const int tex_lanes = op == FOP_TEX ? 0x3 : op == FOP_TXP ? 0xB : 0;

    for (c = 0; c < 4; c++) {
        if ((tex_lanes ? tex_lanes : fixed ? fixed : mask) >> c & 1) {
            lanes |= 1u << ((swz >> (2 * c)) & 3);
        }
    }
    return lanes;
}

// Liveness per lane: four bits per temp, as two u64 halves (temps 0-15 and 16-31 cover the generators' needs).
typedef struct LaneSet {
    u64 lo, hi;
} LaneSet;

static bool lane_get(const LaneSet* s, int r, int lanes)
{
    u64 bits = r < 16 ? s->lo >> (4 * r) : s->hi >> (4 * (r - 16));

    return (bits & (u64) lanes) != 0;
}

static void lane_set(LaneSet* s, int r, u32 lanes, bool on)
{
    u64 m = (u64) (lanes & 0xF) << (4 * (r & 15));

    if (r < 16) {
        s->lo = on ? s->lo | m : s->lo & ~m;
    } else {
        s->hi = on ? s->hi | m : s->hi & ~m;
    }
}

// Returns false (and changes nothing) when the program is outside what the pass handles.
static bool compact(FpProg* p)
{
    static s8 wr[FP_MAXI], rd[FP_MAXI][3];
    static u8 wmask[FP_MAXI], rlanes[FP_MAXI][3];
    static LaneSet live_in[FP_MAXI + 1];
    static int wseg[FP_MAXI], rseg[FP_MAXI][3];
    static int seg_start[FP_MAXSEG], seg_end[FP_MAXSEG], seg_phys[FP_MAXSEG];
    static bool seg_half[FP_MAXSEG];
    int busy_until[2 * FP_REGS], cur[FP_REGS];
    u8 kind[FP_REGS]; // of a register: 0 unused, 1 halves, 2 full
    int nseg = 0, i, j, r, k, max_phys = 0, out_seg;
    bool out_used = false;

    if (p->n == 0 || p->depth || p->err) {
        return false;
    }
    for (i = 0; i < p->n; i++) {
        u32 w0 = p->w[i][0];
        int ns = op_sources(w0);

        // Temp 0 is the colour output (and what unused sources name): it is never renamed.
        r = (int) ((w0 >> 1) & 0x3F);
        if (r >= 32) {
            return false;
        }
        wr[i] = (s8) (r != 0 ? r : -1);
        wmask[i] = (u8) ((w0 >> 9) & 0xF);
        for (j = 0; j < 3; j++) {
            u32 sb = p->w[i][1 + j];

            r = (int) ((sb >> 2) & 0x3F);
            rd[i][j] = (s8) (j < ns && (sb & 3) == FS_TEMP && r != 0 ? r : -1);
            if (rd[i][j] >= 32) {
                return false;
            }
            rlanes[i][j] = (u8) (rd[i][j] >= 0 ? lanes_read(p->w[i], j) : 0);
        }
    }
    // Liveness, backward, per lane: live before i = read by i, or live after i and not written by i.
    memset(&live_in[p->n], 0, sizeof(LaneSet));
    for (i = p->n - 1; i >= 0; i--) {
        LaneSet s = live_in[i + 1];

        if (wr[i] >= 0) {
            lane_set(&s, wr[i], wmask[i], false);
        }
        for (j = 0; j < 3; j++) {
            if (rd[i][j] >= 0) {
                lane_set(&s, rd[i][j], rlanes[i][j], true);
            }
        }
        live_in[i] = s;
    }
    // A lane live at the start is read before anything writes it: leave the program as it is.
    if (live_in[0].lo != 0 || live_in[0].hi != 0) {
        fp_stats_skipped++;
        return false;
    }
    // Segments, forward: a write to a register with no live lane before it starts a new one; reads and the writes
    // while a lane is live stay in the current one.
    for (r = 0; r < FP_REGS; r++) {
        cur[r] = -1;
    }
    for (i = 0; i < p->n; i++) {
        for (j = 0; j < 3; j++) {
            rseg[i][j] = -1;
            if (rd[i][j] >= 0) {
                r = rd[i][j];
                if (cur[r] < 0) {
                    fp_stats_skipped++;
                    return false;
                }
                rseg[i][j] = cur[r];
                if (seg_end[cur[r]] < i) {
                    seg_end[cur[r]] = i;
                }
            }
        }
        wseg[i] = -1;
        if (wr[i] >= 0) {
            r = wr[i];
            if (cur[r] < 0 || !lane_get(&live_in[i], r, 0xF)) {
                if (nseg >= FP_MAXSEG) {
                    return false;
                }
                cur[r] = nseg;
                seg_start[nseg] = i;
                seg_end[nseg] = i;
                seg_half[nseg] = half_mode != 0 && ((p->half >> r) & 1);
                nseg++;
            }
            wseg[i] = cur[r];
        }
    }
    // The last instruction copies the result to the output register: the result is made there instead, and the copy
    // goes. Only when nothing else writes the output.
    out_seg = -1;
    for (i = 0; i < p->n - 1; i++) {
        if (wr[i] < 0) {
            out_used = true;
        }
    }
    {
        const u32* w = p->w[p->n - 1];

        if (!out_used && ((w[0] >> 24) & 0x3F) == FOP_MOV && ((w[0] >> 9) & 0xF) == 0xF && !(w[0] >> 31) &&
            wr[p->n - 1] < 0 && rseg[p->n - 1][0] >= 0 && ((w[1] >> 9) & 0xFF) == 0xE4 && !((w[1] >> 17) & 1)) {
            out_seg = rseg[p->n - 1][0];
            p->n--;
        }
    }
    if (out_seg >= 0) {
        p->half_out = seg_half[out_seg];
    } else if (!out_used && half_mode != 0 && p->half != 0) {
        p->half_out = true;
    }
    // Linear scan over segments in start order (they were made at their first write): each takes the lowest
    // register free by then. A register whose last read is the instruction that starts the new segment is free:
    // the instruction reads the old value before it writes the new one. Slots are half registers: R(n) is H(2n) and
    // H(2n + 1). One register holds halves or a full value for the whole program, never both in turn, which the RSX
    // would need fences for.
    for (r = 0; r < 2 * FP_REGS; r++) {
        busy_until[r] = -1;
    }
    memset(kind, 0, sizeof(kind));
    kind[0] = out_used ? 2 : p->half_out ? 1 : 2;
    for (k = 0; k < nseg; k++) {
        bool h = seg_half[k];
        int want = h ? 1 : 2, at = -1;

        if (k == out_seg) {
            at = 0;
        } else {
            for (r = 0; r < 2 * FP_REGS; r += h ? 1 : 2) {
                if (kind[r / 2] != 0 && kind[r / 2] != want) {
                    continue;
                }
                if (busy_until[r] > seg_start[k] || (!h && busy_until[r + 1] > seg_start[k])) {
                    continue;
                }
                // The output register: until the result starts in it.
                if (r == 0 && (out_used || (out_seg >= 0 && seg_end[k] > seg_start[out_seg]))) {
                    continue;
                }
                at = r;
                break;
            }
            if (at < 0 || at / 2 >= 24) {
                p->n += out_seg >= 0;
                p->half_out = false;
                return false;
            }
        }
        seg_phys[k] = at;
        kind[at / 2] = (u8) want;
        busy_until[at] = seg_end[k];
        if (!h) {
            busy_until[at + 1] = seg_end[k];
        }
        if (at / 2 > max_phys) {
            max_phys = at / 2;
        }
    }
    for (i = 0; i < p->n; i++) {
        bool hd = wseg[i] >= 0 ? seg_half[wseg[i]] : p->half_out;
        int at = wseg[i] >= 0 ? seg_phys[wseg[i]] : 0;

        p->w[i][0] = (p->w[i][0] & ~(0x7Fu << 1)) | (u32) (hd ? at | 1 << 6 : at / 2) << 1;
        if (hd && half_mode == 2) {
            p->w[i][0] |= 1u << 22;
        }
        for (j = 0; j < 3; j++) {
            if (rseg[i][j] >= 0) {
                at = seg_phys[rseg[i][j]];
                p->w[i][1 + j] = (p->w[i][1 + j] & ~(0x7Fu << 2)) |
                                 (u32) (seg_half[rseg[i][j]] ? at | 1 << 6 : at / 2) << 2;
            }
        }
    }
    // Dusklight PS3: a copy the renaming made into a register onto itself (the result already made where it is
    // copied to) does nothing: it goes. Only a plain MOV: no saturation, no scale, no negation, each lane it writes
    // read from the same lane, the same register in the same precision.
    for (i = p->n - 1; i >= 0; i--) {
        const u32* w = p->w[i];
        const u32 mask = (w[0] >> 9) & 0xF, swz = (w[1] >> 9) & 0xFF;
        bool same = ((w[0] >> 24) & 0x3F) == FOP_MOV && !(w[0] >> 31) && !((w[2] >> 28) & 7) && (w[1] & 3) == FS_TEMP &&
                    !((w[1] >> 17) & 1) && ((w[1] >> 2) & 0x7F) == ((w[0] >> 1) & 0x7F) && mask != 0;
        int c;

        for (c = 0; c < 4 && same; c++) {
            if (((mask >> c) & 1) && ((swz >> (2 * c)) & 3) != (u32) c) {
                same = false;
            }
        }
        if (same) {
            remove_instr(p, i);
            fp_stats_dead++;
        }
    }
    fp_stats_programs++;
    fp_stats_regs_before += (unsigned) (p->max_temp + 1 < 2 ? 2 : p->max_temp + 1);
    p->max_temp = max_phys;
    fp_stats_regs_after += (unsigned) (p->max_temp + 1 < 2 ? 2 : p->max_temp + 1);
    return true;
}

int fp_end(FpProg* p)
{
    int slots, len, i;

    if (!s_text && !p->err) {
        fp_stats_instr_before += (unsigned) p->n;
        if (s_propagate) {
            propagate(p);
        }
        if (s_peephole) {
            peephole(p);
        }
        fp_stats_instr_after += (unsigned) p->n;
    }
    if (s_compact && !s_text) {
        compact(p);
    }
    if (p->drop_zero && p->n + 2 <= FP_MAXI) {
        // DP4C RC.x, colour, { 1, 1, 1, (0.5 - drop_zero) / 255 }; KIL LE.x. Behind the passes above, which do not know either.
        const u32 out = (p->half_out ? 1u << 8 : 0) | 0xE4u << 9, unused = 0xE4u << 9;
        u32* w = p->w[p->n];

        w[0] = (u32) FOP_DP4 << 24 | 1u << 30 | 0x3Fu << 1 | 1u << 9 | 1u << 8;
        w[1] = out | 7u << 18 | 0xE4u << 21;
        w[2] = unused | FS_CONST;
        w[3] = unused;
        w = p->w[p->n + 1];
        w[0] = 0x12u << 24 | 1u << 30 | 0x3Fu << 1 | 1u << 9;
        w[1] = unused | 3u << 18;
        w[2] = w[3] = unused;
        p->kc[p->n] = fp_const(p, 1.0f, 1.0f, 1.0f, (0.5f - (float) p->drop_zero) / 255.0f);
        p->kc[p->n + 1] = -1;
        p->n += 2;
    }
    if (p->n) {
        p->w[p->n - 1][0] |= 1;
    }
    slots = p->n;
    for (i = 0; i < p->n; i++) {
        slots += p->kc[i] >= 0;
    }
    if (!s_text) {
        return slots;
    }
    len = snprintf(p->text, sizeof(p->text), "!!ARBfp1.0\nOPTION NV_fragment_program2;\n");
    for (i = 0; i < 16; i++) {
        if (p->texcoords & (1u << i)) {
            len += snprintf(p->text + len, sizeof(p->text) - len,
                            "#var float%d tc%d : $vin.TEXCOORD%d : TEX%d : %d : 1\n",
                            (p->texcoords4 & (1u << i)) ? 4 : 2, i, i, i, i + 1);
        }
    }
    // cgcomp takes constant values from cgc's "#const" comments and skips PARAM, whose long lines crash it.
    for (i = 0; i < p->nc; i++) {
        len += snprintf(p->text + len, sizeof(p->text) - len, "#const c[%d] = %.9g %.9g %.9g %.9g\n", i, p->c[i][0],
                        p->c[i][1], p->c[i][2], p->c[i][3]);
    }
    for (i = 1; i <= p->max_temp; i++) {
        len += snprintf(p->text + len, sizeof(p->text) - len, "TEMP R%d;\n", i);
    }
    len += snprintf(p->text + len, sizeof(p->text) - len, "OUTPUT oCol = result.color;\n%sEND\n", s_body);
    p->tlen = len;
    return slots;
}

static u32 half_swap(u32 v)
{
    return v << 16 | v >> 16;
}

int fp_ucode(const FpProg* p, u32* out, int max_words)
{
    int k = 0, i, j;

    for (i = 0; i < p->n; i++) {
        if (k + 8 > max_words) {
            return -1;
        }
        for (j = 0; j < 4; j++) {
            out[k++] = half_swap(p->w[i][j]);
        }
        if (p->kc[i] >= 0) {
            for (j = 0; j < 4; j++) {
                u32 v;

                memcpy(&v, &p->c[p->kc[i]][j], sizeof(v));
                out[k++] = half_swap(v);
            }
        }
    }
    return k;
}

int fp_num_regs(const FpProg* p)
{
    return p->max_temp + 1 < 2 ? 2 : p->max_temp + 1;
}
