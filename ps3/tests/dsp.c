// The GameCube's DSP, after Dolphin's DSP interpreter (GPL-2.0-or-later). Addresses in main memory are the test's own.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

enum {
    SR_C = 1, SR_O = 2, SR_Z = 4, SR_S = 8, SR_AS = 0x10, SR_TT = 0x20, SR_LZ = 0x40, SR_OS = 0x80,
    SR_IE = 0x200, SR_AM = 0x2000, SR_SXM = 0x4000, SR_SU = 0x8000,
};

enum { R_IX = 4, R_WR = 8, R_ST = 12, R_ACH = 16, R_CR = 18, R_SR, R_PL, R_PM, R_PH, R_PM2, R_AXL = 24, R_AXH = 26, R_ACL = 28, R_ACM = 30 };

static u16 iram[0x2000], dram[0x1000], hw[0x100];
static const u16* rom;
static const u8* aram;
static u16 r[24]; // address, index, wrap, stacks' tops, and the control registers; the rest is below
static u16 axl[2], axh[2];
static s64 ac[2]; // 40 bits, sign-extended
static u16 stack[4][32];
static unsigned sp[4];
static u16 pc, insn_pc;
static int irq, idle;
static u32 mailbox;
static int mail_full;
static u32 acc_start, acc_end, acc_cur;
static int acc_stopped;

uint32_t dsp_last_mail;
uint64_t dsp_steps;
int dsp_trace;
uint8_t dsp_seen[0x2000];

#define SR r[R_SR]

static void die(const char* what, unsigned v)
{
    fprintf(stderr, "DSP: %s %04x at %04x (%04x)\n", what, v, insn_pc, iram[insn_pc & 0x1FFF]);
    abort();
}

static s64 ext40(s64 v)
{
    return (s64) ((u64) v << 24) >> 24;
}

static int clamp16(int v)
{
    return v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v;
}

static u8 aram_at(u32 a)
{
    return aram[a & 0xFFFFFF];
}

static u16 read_sample(void)
{
    u16 fmt = hw[0xD1];
    const s16* coef = (const s16*) &hw[0xA0];
    int c = (hw[0xDA] >> 4) & 7;
    s16 raw;
    s16 val;
    u32 step = 2;

    if (acc_stopped) {
        return 0;
    }
    switch (fmt & 3) {
    case 0:
        raw = (s16) (acc_cur & 1 ? aram_at(acc_cur >> 1) & 15 : aram_at(acc_cur >> 1) >> 4);
        break;
    case 1:
        raw = aram_at(acc_cur);
        break;
    case 2:
        raw = (s16) (aram_at(acc_cur * 2) << 8 | aram_at(acc_cur * 2 + 1));
        break;
    default:
        die("sample format", fmt);
        return 0;
    }
    if (((fmt >> 2) & 3) == 0) {
        raw = (s16) (raw >= 8 ? raw - 16 : raw);
        val = (s16) clamp16((1 << (hw[0xDA] & 15)) * raw +
                            ((0x400 + coef[c * 2] * (s16) hw[0xDB] + coef[c * 2 + 1] * (s16) hw[0xDC]) >> 11));
        acc_cur++;
        if ((acc_end & 15) == 0 && acc_cur == acc_end) {
            acc_cur = acc_start + 1;
        } else if ((acc_end & 15) == 1 && acc_cur == acc_end - 1) {
            acc_cur = acc_start;
        } else if ((acc_cur & 15) == 0) {
            hw[0xDA] = aram_at(acc_cur >> 1);
            acc_cur += 2;
            step += 2;
        }
    } else if (((fmt >> 2) & 3) == 2) {
        int shift = (fmt >> 4) == 0 ? 11 : (fmt >> 4) == 1 ? 0 : 16;
        val = (s16) (((s16) hw[0xDE] * raw >> shift) + (coef[c * 2] * (s16) hw[0xDB] >> shift) +
                     (coef[c * 2 + 1] * (s16) hw[0xDC] >> shift));
        acc_cur++;
    } else {
        die("sample format", fmt);
        return 0;
    }
    hw[0xDC] = hw[0xDB];
    hw[0xDB] = (u16) val;
    if (acc_cur == acc_end + step - 1) {
        acc_cur = acc_start;
        acc_stopped = 1;
        irq |= 1 << 5;
    }
    return (u16) val;
}

static void dma(u16 bytes)
{
    u8* main = (u8*) (uintptr_t) ((u32) hw[0xCE] << 16 | hw[0xCF]);
    u16 at = hw[0xCD];
    u16* mem = hw[0xC9] & 2 ? iram : dram;

    if (at + bytes / 2 > (hw[0xC9] & 2 ? 0x2000 : 0x1000) || (bytes & 3) || ((uintptr_t) main & 3)) {
        die("DMA", at);
    }
    if (hw[0xC9] & 1) {
        memcpy(main, mem + at, bytes);
    } else {
        memcpy(mem + at, main, bytes);
    }
}

static u16 rd(u16 a)
{
    if (a < 0x1000) {
        return dram[a];
    }
    if (a >= 0x1000 && a < 0x1800) {
        return rom[a - 0x1000];
    }
    if (a < 0xFF00) {
        die("read", a);
    }
    switch (a & 0xFF) {
    case 0xFC: // the CPU takes a mail at once
        return 0;
    case 0xFE:
        if (!mail_full) {
            idle = 1;
        }
        return mail_full ? (u16) (mailbox >> 16 | 0x8000) : 0;
    case 0xFF:
        mail_full = 0;
        return (u16) mailbox;
    case 0xD4: return (u16) (acc_start >> 16);
    case 0xD5: return (u16) acc_start;
    case 0xD6: return (u16) (acc_end >> 16);
    case 0xD7: return (u16) acc_end;
    case 0xD8: return (u16) (acc_cur >> 16);
    case 0xD9: return (u16) acc_cur;
    case 0xDD: return read_sample();
    default: return hw[a & 0xFF];
    }
}

static void set_hi(u32* v, u16 x)
{
    *v = (u32) x << 16 | (u16) *v;
}

static void set_lo(u32* v, u16 x)
{
    *v = (*v & 0xFFFF0000) | x;
}

static void wr(u16 a, u16 v)
{
    if (a < 0x1000) {
        dram[a] = v;
        return;
    }
    if (a < 0xFF00) {
        die("write", a);
    }
    switch (a & 0xFF) {
    case 0xCB: dma(v); break;
    case 0xD4: set_hi(&acc_start, v); break;
    case 0xD5: set_lo(&acc_start, v); break;
    case 0xD6: set_hi(&acc_end, v); break;
    case 0xD7: set_lo(&acc_end, v); break;
    case 0xD8: set_hi(&acc_cur, v); break;
    case 0xD9: set_lo(&acc_cur, v); break;
    case 0xFC: dsp_last_mail = (u32) v << 16; break;
    case 0xFD: dsp_last_mail |= v; break;
    case 0xDC:
        acc_stopped = 0;
        // fall through
    default: hw[a & 0xFF] = v; break;
    }
}

static void push(int s, u16 v)
{
    sp[s] = (sp[s] + 1) & 31;
    stack[s][sp[s]] = r[R_ST + s];
    r[R_ST + s] = v;
}

static u16 pop(int s)
{
    u16 v = r[R_ST + s];
    r[R_ST + s] = stack[s][sp[s]];
    sp[s] = (sp[s] - 1) & 31;
    return v;
}

static u16 reg(int i)
{
    if (i >= R_ACM) {
        s64 a = ac[i - R_ACM];
        if ((SR & SR_SXM) && a != (s32) a) {
            return a > 0 ? 0x7FFF : 0x8000;
        }
        return (u16) (a >> 16);
    }
    if (i >= R_ACL) return (u16) ac[i - R_ACL];
    if (i >= R_AXH) return axh[i - R_AXH];
    if (i >= R_AXL) return axl[i - R_AXL];
    if (i == R_ACH || i == R_ACH + 1) return (u16) (ac[i - R_ACH] >> 32);
    if (i >= R_ST && i < R_ST + 4) return pop(i - R_ST);
    return r[i];
}

static void set_reg(int i, u16 v)
{
    if (i >= R_ACM) {
        ac[i - R_ACM] = (ac[i - R_ACM] & ~(s64) 0xFFFF0000) | (s64) v << 16;
    } else if (i >= R_ACL) {
        ac[i - R_ACL] = (ac[i - R_ACL] & ~(s64) 0xFFFF) | v;
    } else if (i >= R_AXH) {
        axh[i - R_AXH] = v;
    } else if (i >= R_AXL) {
        axl[i - R_AXL] = v;
    } else if (i == R_ACH || i == R_ACH + 1) {
        ac[i - R_ACH] = (s64) (s8) v << 32 | (u32) ac[i - R_ACH];
    } else if (i >= R_ST && i < R_ST + 4) {
        push(i - R_ST, v);
    } else {
        r[i] = i == R_CR || i == R_PH ? v & 0xFF : i == R_SR ? v & ~0x100 : v;
    }
}

// A load of a middle part fills the whole accumulator in 40-bit mode.
static void load(int i, u16 v)
{
    set_reg(i, v);
    if (i >= R_ACM && (SR & SR_SXM)) {
        ac[i - R_ACM] = (s64) (s16) v << 16;
    }
}

static u16 step_up(int i)
{
    u32 a = r[i], w = r[R_WR + i], n = a + 1;
    return (u16) ((n ^ a) > ((w | 1) << 1) ? n - w - 1 : n);
}

static u16 step_down(int i)
{
    u32 a = r[i], w = r[R_WR + i], n = a + w;
    return (u16) (((n ^ a) & ((w | 1) << 1)) > w ? n - w - 1 : n);
}

static u16 step_by(int i, s16 by)
{
    u32 a = r[i], w = r[R_WR + i], n = a + (u32) (s32) by;
    u32 d = (n ^ a ^ (u32) (s32) by) & ((w | 1) << 1);
    if (by >= 0) {
        n -= d > w ? w + 1 : 0;
    } else {
        n += (((n + w + 1) ^ n) & d) <= w ? w + 1 : 0;
    }
    return (u16) n;
}

static u16 step_back(int i)
{
    s16 by = (s16) r[R_IX + i];
    u32 a = r[i], w = r[R_WR + i], ix = (u32) (s32) by, n = a - ix;
    u32 d = (n ^ a ^ ~ix) & ((w | 1) << 1);
    if (ix > 0xFFFF8000) {
        n -= d > w ? w + 1 : 0;
    } else {
        n += (((n + w + 1) ^ n) & d) <= w ? w + 1 : 0;
    }
    return (u16) n;
}

static s64 prod(void)
{
    return ((s64) (s8) r[R_PH] << 32) + (((s64) r[R_PM] + r[R_PM2]) << 16 | r[R_PL]);
}

static s64 round16(s64 v)
{
    return (v + (v & 0x10000 ? 0x8000 : 0x7FFF)) & ~(s64) 0xFFFF;
}

static void set_prod(s64 v)
{
    r[R_PL] = (u16) v;
    r[R_PM] = (u16) (v >> 16);
    r[R_PH] = (u16) (v >> 32) & 0xFF;
    r[R_PM2] = 0;
}

// sign: 0 both signed, 1 both unsigned, 2 only b signed; the last two only in the unsigned mode.
static s64 mul(u16 a, u16 b, int sign)
{
    s64 p = sign == 1 && (SR & SR_SU) ? (s64) ((u32) a * b) : sign == 2 && (SR & SR_SU) ? (s64) ((s32) a * (s16) b)
                                                                                      : (s64) ((s16) a * (s16) b);
    return SR & SR_AM ? p : p * 2;
}

static void flags(s64 v, int carry, int over)
{
    SR &= ~0x3F;
    SR |= (carry ? SR_C : 0) | (over ? SR_O | SR_OS : 0) | (v == 0 ? SR_Z : 0) | (v < 0 ? SR_S : 0) | (v != (s32) v ? SR_AS : 0) |
          ((v & 0xC0000000) == 0 || (v & 0xC0000000) == 0xC0000000 ? SR_TT : 0);
}

static void flags16(int d)
{
    s16 v = (s16) (ac[d] >> 16);
    int top = (u16) v >> 14;
    SR &= ~0x3F;
    SR |= (v == 0 ? SR_Z : 0) | (v < 0 ? SR_S : 0) | (ac[d] != (s32) ac[d] ? SR_AS : 0) | (top == 0 || top == 3 ? SR_TT : 0);
}

static void set_acc(int d, s64 v)
{
    ac[d] = ext40(v);
    flags(ac[d], 0, 0);
}

static void add(int d, s64 a, s64 b)
{
    s64 v = ext40(a + b);
    ac[d] = v;
    flags(v, (u64) a > (u64) v, ((a ^ v) & (b ^ v)) < 0);
}

static s64 sub_flags(s64 a, s64 b)
{
    s64 v = ext40(a - b);
    flags(v, (u64) a >= (u64) v, ((a ^ v) & (-b ^ v)) < 0);
    return v;
}

static int cond(int c)
{
    int less = !(SR & SR_O) != !(SR & SR_S);
    int z = (SR & SR_Z) != 0;
    int v;

    if ((c & 15) >= 14) {
        return (c & 15) == 15 || (SR & SR_O);
    }
    switch ((c >> 1) & 7) {
    case 0: v = !less; break;
    case 1: v = !less && !z; break;
    case 2: v = !z; break;
    case 3: v = !(SR & SR_C); break;
    case 4: v = !(SR & SR_AS); break;
    case 5: v = !(!(SR & (SR_AS | SR_TT)) || z); break;
    default: v = !(SR & SR_LZ); break;
    }
    return c & 1 ? !v : v;
}

static int words(u16 op)
{
    return (op & 0xFFE0) == 0x60 || (op & 0xFFC0) == 0x80 || (op & 0xFFC0) == 0xC0 || (op & 0xFF00) == 0x1100 || (op & 0xFF00) == 0x1600 ||
                   (op & 0xFFF0) == 0x2B0 || (op & 0xFFF0) == 0x290 || ((op & 0xFE00) == 0x200 && (op & 0x1F) == 0 && (op & 0xE0) != 0x60 && (op & 0xE0) != 0xE0) ||
                   (op & 0xFEFF) == 0x260
               ? 2
               : 1;
}

static s64 shift_reg(s64 v, u16 by, int arith, int left)
{
    int n = (by & 0x3F) == 0 ? 0 : by & 0x40 ? (by & 0x3F) - 0x40 : by & 0x3F;
    u64 u = (u64) v & 0xFFFFFFFFFFull;
    n = left ? n : -n;
    return n >= 0 ? (s64) ((u64) (arith ? (u64) v : u) << n) : arith ? v >> -n : (s64) (u >> -n);
}

// The loads of the second half of an instruction take effect after the first half.
static struct { int reg; u16 v; } late[4];
static int lates;

static void later(int i, u16 v)
{
    late[lates].reg = i;
    late[lates++].v = v;
}

static u16 bump(int i, int by_index)
{
    return by_index ? step_by(i, (s16) r[R_IX + i]) : step_up(i);
}

static void extension(u16 op)
{
    int s = op & 3;

    if ((op & 0xFC) == 0) {
        return;
    }
    if (op < 0x10) {
        later(s, (op & 0xC) == 4 ? step_down(s) : bump(s, (op & 0xC) == 0xC));
    } else if (op < 0x20) {
        later(R_AXL + ((op >> 2) & 3), reg(R_ACL + s));
    } else if (op < 0x40) {
        wr(r[s], reg(R_ACL + ((op >> 3) & 3)));
        later(s, bump(s, op & 4));
    } else if (op < 0x80) {
        int d = R_AXL + ((op >> 3) & 7);
        u16 v = rd(r[s]);
        if (d >= R_ACM && (SR & SR_SXM)) {
            later(d - R_ACM + R_ACH, v & 0x8000 ? 0xFFFF : 0);
            later(d, v);
            later(d - R_ACM + R_ACL, 0);
        } else {
            later(d, v);
        }
        later(s, bump(s, op & 4));
    } else if (op < 0xC0) {
        int to = op & 2 ? 0 : 3;
        wr(r[to], reg(R_ACM + (op & 1)));
        later(R_AXL + ((op >> 4) & 3), rd(r[3 - to]));
        later(3, bump(3, op & 8));
        later(0, bump(0, op & 4));
    } else {
        int d = (op >> 5) & 1, e = (op >> 4) & 1;
        int a = s == 3 ? d : s;
        u16 v = rd(r[a]);
        u16 v3 = r[a] >> 10 == r[3] >> 10 ? v : rd(r[3]);
        later(s == 3 ? R_AXH + e : R_AXL + d * 2, v);
        later(s == 3 ? R_AXL + e : R_AXL + 1 + e * 2, v3);
        later(a, bump(a, op & 4));
        later(3, bump(3, op & 8));
    }
}

static u16 part(int i, int high)
{
    return high ? axh[i] : axl[i];
}

static s64 ax32(int i)
{
    return (s32) ((u32) axh[i] << 16 | axl[i]);
}

static s64 ax_part(int i)
{
    return (s64) (s16) (i < 2 ? axl[i] : axh[i - 2]) << 16;
}

static void arithmetic(u16 op)
{
    int d = (op >> 8) & 1, s = (op >> 9) & 1, r3 = (op >> 11) & 1;
    s64 old = prod();
    s64 p = 0;
    int multiplies = 0;

    switch (op >> 12) {
    case 3: {
        u16 m = (u16) (ac[d] >> 16), o = (u16) (ac[1 - d] >> 16);
        int k = (op >> 9) & 7;
        if (op & 0x80) {
            switch (k) {
            case 0: m ^= o; break;
            case 1: m = (u16) ~m; break;
            case 2: case 3: set_acc(d, shift_reg(ac[d], axh[s], 0, 1)); return;
            case 4: case 5: set_acc(d, shift_reg(ac[d], axh[s], 1, 1)); return;
            default: set_acc(d, shift_reg(ac[d], o, k == 7, 1)); return;
            }
        } else {
            switch (k) {
            case 0: case 1: m ^= axh[s]; break;
            case 2: case 3: m &= axh[s]; break;
            case 4: case 5: m |= axh[s]; break;
            case 6: m &= o; break;
            default: m |= o; break;
            }
        }
        ac[d] = (ac[d] & ~(s64) 0xFFFF0000) | (s64) m << 16;
        flags16(d);
        return;
    }
    case 4: case 5: {
        int k = (op >> 9) & 7;
        s64 b = k < 4 ? ax_part(k) : k < 6 ? ax32(s) : k == 6 ? ac[1 - d] : prod();
        if (op >> 12 == 4) {
            add(d, ac[d], b);
        } else {
            ac[d] = sub_flags(ac[d], b);
        }
        return;
    }
    case 6: {
        int k = (op >> 9) & 7;
        set_acc(d, k < 4 ? ax_part(k) : k < 6 ? ax32(s) : k == 6 ? ac[1 - d] : prod());
        return;
    }
    case 7:
        switch ((op >> 9) & 7) {
        case 0: case 1: add(d, ac[d], axl[s]); return;
        case 2: add(d, ac[d], 0x10000); return;
        case 3: add(d, ac[d], 1); return;
        case 4: ac[d] = sub_flags(ac[d], 0x10000); return;
        case 5: ac[d] = sub_flags(ac[d], 1); return;
        case 6: ac[d] = sub_flags(0, ac[d]); return;
        default: set_acc(d, -prod()); return;
        }
    case 8:
        switch ((op >> 8) & 15) {
        case 0: case 8: return;
        case 1: case 9: set_acc(r3, 0); return;
        case 2: sub_flags(ac[0], ac[1]); return;
        case 3: set_prod(mul(axh[0], axh[0], 0)); return;
        case 4: r[R_PL] = 0; r[R_PM] = 0xFFF0; r[R_PH] = 0xFF; r[R_PM2] = 0x10; return;
        case 5: flags(prod(), 0, 0); return;
        case 6: case 7: {
            s16 v = (s16) axh[d];
            int top = (u16) v >> 14;
            SR &= ~0x3F;
            SR |= (v == 0 ? SR_Z : 0) | (v < 0 ? SR_S : 0) | (top == 0 || top == 3 ? SR_TT : 0);
            return;
        }
        case 10: SR &= ~SR_AM; return;
        case 11: SR |= SR_AM; return;
        case 12: SR &= ~SR_SU; return;
        case 13: SR |= SR_SU; return;
        case 14: SR &= ~SR_SXM; return;
        default: SR |= SR_SXM; return;
        }
    case 9: case 10: case 11: case 12: case 13: {
        int t = (op >> 12) & 1;
        if ((op & 0x700) == 0x100) {
            switch (op >> 12) {
            case 9: set_acc(r3, ac[r3] >> 16); return;
            case 10: set_acc(r3, ac[r3] < 0 ? -ac[r3] : ac[r3]); return;
            case 11: flags(ac[r3], 0, 0); return;
            default: sub_flags(ac[r3], (s64) (s16) axh[t] << 16); return;
            }
        }
        if (op >> 12 == 9) {
            p = mul(axl[r3], axh[r3], 0);
        } else if (op >> 12 < 12) {
            u16 a = part(0, t), b = part(1, r3);
            p = t && r3 ? mul(a, b, 0) : t ? mul(b, a, 2) : r3 ? mul(a, b, 2) : mul(a, b, 1);
        } else {
            p = mul((u16) (ac[t] >> 16), axh[r3], 0);
        }
        multiplies = 1;
        break;
    }
    case 14: {
        int t = d;
        p = op & 0x800 ? mul((u16) (ac[s] >> 16), axh[t], 0) : mul(part(0, s), part(1, t), 0);
        set_prod(op & 0x400 ? old - p : old + p);
        return;
    }
    case 15:
        switch ((op >> 9) & 7) {
        case 0: set_acc(d, (s64) ((u64) ac[d] << 16)); return;
        case 1: set_prod(old + mul(axl[d], axh[d], 0)); return;
        case 2: set_acc(d, (s64) (((u64) ac[d] & 0xFFFFFFFFFFull) >> 16)); return;
        case 3: set_prod(old - mul(axl[d], axh[d], 0)); return;
        case 4: case 5: {
            s64 v = ext40(round16(old) + (ax32(s) & ~(s64) 0xFFFF));
            ac[d] = v;
            flags(v, (u64) old > (u64) v, 0);
            return;
        }
        case 6: set_acc(d, round16(ac[d])); return;
        default: set_acc(d, round16(old)); return;
        }
    }
    if (multiplies) {
        s64 a = ac[d];
        set_prod(p);
        switch ((op >> 9) & 3) {
        case 0: return;
        case 1: set_acc(d, round16(old)); return;
        case 2: set_acc(d, a + old); return;
        default: set_acc(d, old); return;
        }
    }
}

static void start_loop(u16 count, u16 end)
{
    if (count != 0) {
        push(0, pc);
        push(2, end);
        push(3, count);
    } else {
        pc = (u16) (end + words(iram[end]));
    }
}

static void other(u16 op)
{
    int d = (op >> 8) & 1;

    if (op < 0x4) {
        return;
    } else if (op < 0x10) {
        int i = op & 3;
        r[i] = op < 8 ? step_down(i) : op < 0xC ? step_up(i) : step_back(i);
    } else if (op < 0x20) {
        r[op & 3] = step_by(op & 3, (s16) r[R_IX + ((op >> 2) & 3)]);
    } else if (op == 0x21) {
        die("halt", 0);
    } else if (op >= 0x40 && op < 0x60) {
        start_loop(reg(op & 31), pc);
    } else if (op >= 0x60 && op < 0x80) {
        u16 end = iram[pc++];
        start_loop(reg(op & 31), end);
    } else if (op >= 0x80 && op < 0xA0) {
        load(op & 31, iram[pc++]);
    } else if (op >= 0xC0 && op < 0xE0) {
        load(op & 31, rd(iram[pc++]));
    } else if (op >= 0xE0 && op < 0x100) {
        u16 a = iram[pc++];
        wr(a, reg(op & 31));
    } else if ((op & 0xFFF0) == 0x270) {
        pc += cond(op) ? 0 : words(iram[pc]);
    } else if ((op & 0xFFF0) == 0x290) {
        u16 a = iram[pc++];
        pc = cond(op) ? a : pc;
    } else if ((op & 0xFFF0) == 0x2B0) {
        u16 a = iram[pc++];
        if (cond(op)) {
            push(0, pc);
            pc = a;
        }
    } else if (op == 0x2CA || op == 0x2CB) {
        set_acc(0, shift_reg(ac[0], (u16) (ac[1] >> 16), op & 1, 0));
    } else if ((op & 0xFFF0) == 0x2D0) {
        pc = cond(op) ? pop(0) : pc;
    } else if ((op & 0xFFF0) == 0x2F0) {
        if (cond(op)) {
            SR = pop(1);
            pc = pop(0);
        }
    } else if ((op & 0xFEF0) == 0x210) {
        int i = op & 3;
        load(R_ACM + d, iram[r[i] & 0x1FFF]);
        r[i] = (op & 0xC) == 0 ? r[i] : (op & 0xC) == 4 ? step_down(i) : bump(i, (op & 0xC) == 0xC);
    } else if ((op & 0xFE1F) == 0x200) {
        u16 v = iram[pc++];
        u16 m = (u16) (ac[d] >> 16);
        switch ((op >> 5) & 7) {
        case 0: add(d, ac[d], (s64) (s16) v << 16); return;
        case 1: m ^= v; break;
        case 2: m &= v; break;
        case 3: m |= v; break;
        case 4: sub_flags(ac[d], (s64) (s16) v << 16); return;
        case 5: SR = (u16) ((m & v) == 0 ? SR | SR_LZ : SR & ~SR_LZ); return;
        case 6: SR = (u16) ((m & v) == v ? SR | SR_LZ : SR & ~SR_LZ); return;
        default: die("instruction", op);
        }
        ac[d] = (ac[d] & ~(s64) 0xFFFF0000) | (s64) m << 16;
        flags16(d);
    } else if ((op & 0xFE00) == 0x400) {
        add(d, ac[d], (s64) (s8) op << 16);
    } else if ((op & 0xFE00) == 0x600) {
        sub_flags(ac[d], (s64) (s8) op << 16);
    } else if ((op & 0xF800) == 0x800) {
        load(R_AXL + ((op >> 8) & 7), (u16) (s8) op);
    } else if ((op & 0xFF00) == 0x1000) {
        start_loop(op & 0xFF, pc);
    } else if ((op & 0xFF00) == 0x1100) {
        u16 end = iram[pc++];
        start_loop(op & 0xFF, end);
    } else if ((op & 0xFE00) == 0x1200) {
        u16 bit = (u16) (1 << ((op & 7) + 6));
        SR = (u16) (d ? SR | bit : SR & ~bit);
    } else if ((op & 0xFE00) == 0x1400) {
        int n = op & 0x3F;
        if (op & 0x40) {
            set_acc(d, op & 0x80 ? ac[d] >> (n ? 0x40 - n : 0) : (s64) (((u64) ac[d] & 0xFFFFFFFFFFull) >> (n ? 0x40 - n : 0)));
        } else {
            set_acc(d, (s64) ((u64) ac[d] << n));
        }
    } else if ((op & 0xFF00) == 0x1600) {
        u16 v = iram[pc++];
        wr((u16) (s8) op, v);
    } else if ((op & 0xFF00) == 0x1700) {
        if (cond(op)) {
            u16 a = r[(op >> 5) & 7];
            if (op & 0x10) {
                push(0, pc);
            }
            pc = a;
        }
    } else if ((op & 0xFC00) == 0x1800) {
        int a = (op >> 5) & 3, i = op & 31;
        if (op & 0x200) {
            wr(r[a], reg(i));
        } else {
            load(i, rd(r[a]));
        }
        switch ((op >> 7) & 3) {
        case 1: r[a] = step_down(a); break;
        case 2: r[a] = step_up(a); break;
        case 3: r[a] = bump(a, 1); break;
        }
    } else if ((op & 0xFC00) == 0x1C00) {
        load((op >> 5) & 31, reg(op & 31));
    } else if ((op & 0xF800) == 0x2000) {
        load(R_AXL + ((op >> 8) & 7), rd((u16) (r[R_CR] << 8 | (op & 0xFF))));
    } else if ((op & 0xFE00) == 0x2800) {
        wr((u16) (r[R_CR] << 8 | (op & 0xFF)), reg(R_ACH + d));
    } else if ((op & 0xFC00) == 0x2C00) {
        wr((u16) (r[R_CR] << 8 | (op & 0xFF)), reg(R_ACL + ((op >> 8) & 3)));
    } else {
        die("instruction", op);
    }
}

// The DSP's own ROM has the innermost mixing loops. These follow Dolphin's free replacement of it (docs/DSP/free_dsp_rom,
// by delroth and others), which was checked against traces of the real one. The 32 samples at ar0 go into the sums at ar2.
static void mix(int ramp)
{
    int from = ramp ? 2 : 3; // the sums go back to where they came from, or to ar3
    u16 to = r[from];
    s64 p = 0;
    int i;

    axl[1] = rd(r[1]);
    if (ramp) {
        u16 delta = rd((u16) (r[1] + 1));
        for (i = 0; i < 32; i++) {
            wr((u16) (r[3] + i), (u16) (axl[1] + i * delta));
        }
        wr(r[1], (u16) (axl[1] + 32 * delta));
    }
    r[1] = (u16) (r[1] + 2);
    for (i = 0; i < 32; i++) {
        s64 sum = (s32) ((u32) rd(r[2]) << 16 | rd((u16) (r[2] + 1)));
        axl[1] = ramp ? rd((u16) (r[3] + i)) : axl[1];
        axh[0] = rd(r[0]++);
        p = mul(axl[1], axh[0], 2);
        sum = ((sum << 16) + p) >> 16;
        wr((u16) (to + 2 * i), (u16) (sum >> 16));
        wr((u16) (to + 2 * i + 1), (u16) sum);
        r[2] = (u16) (r[2] + 2);
    }
    set_prod(p);
    axl[0] = (u16) (p >> 16);
    if (ramp) {
        r[R_IX + 2] = r[3];
        r[R_IX + 3] = r[1];
    } else {
        r[3] = (u16) (r[3] + 64);
        axh[1] = r[3];
    }
}

static void rom_routine(u16 at)
{
    int ramp = at == 0x8282 || at == 0x845D;
    int two = at == 0x80E7 || at == 0x8282;
    u16 first;

    if (at != 0x81F9 && !ramp && !two) {
        die("jump into the DSP's ROM", at);
    }
    mix(ramp);
    if (two) {
        first = axl[0];
        r[0] = r[R_IX];
        r[2] = r[R_IX + 1];
        r[3] = ramp ? r[3] : r[R_IX + 1];
        mix(ramp);
        axh[1] = axl[0];
        axl[0] = first;
    }
    pc = pop(0);
}

void dsp_run(void)
{
    uint64_t limit = dsp_steps + 100000000;

    idle = 0;
    for (;;) {
        u16 op;
        int i;

        if (irq && (SR & SR_IE)) {
            for (i = 7; !(irq >> i & 1); i--) {
            }
            irq &= ~(1 << i);
            push(0, pc);
            push(1, SR);
            pc = (u16) (i * 2);
            SR &= ~SR_IE;
        }
        insn_pc = pc;
        if (pc >= 0x2000) {
            rom_routine(pc);
            insn_pc = pc;
        }
        dsp_seen[pc] = 1;
        op = iram[pc++];
        if (dsp_trace) {
            fprintf(stderr, "%04x %04x ac %010llx %010llx ax %04x.%04x %04x.%04x ar %04x %04x %04x %04x p %010llx sr %04x\n", insn_pc, op,
                    (unsigned long long) ac[0] & 0xFFFFFFFFFFull, (unsigned long long) ac[1] & 0xFFFFFFFFFFull, axh[0], axl[0], axh[1],
                    axl[1], r[0], r[1], r[2], r[3], (unsigned long long) prod() & 0xFFFFFFFFFFull, SR);
        }
        if (op >= 0x3000) {
            lates = 0;
            extension(op & (op < 0x4000 ? 0x7F : 0xFF));
            arithmetic(op);
            for (i = 0; i < lates; i++) {
                set_reg(late[i].reg, late[i].v);
            }
        } else {
            other(op);
        }
        if (idle) {
            pc = insn_pc;
            return;
        }
        if (r[R_ST + 2] != 0 && r[R_ST + 3] != 0 && (u16) (pc - 1) == r[R_ST + 2]) {
            if (--r[R_ST + 3] != 0) {
                pc = r[R_ST];
            } else {
                pop(0);
                pop(2);
                pop(3);
            }
        }
        if (++dsp_steps == limit) {
            die("no end after 100 million instructions", 0);
        }
    }
}

void dsp_mail(uint32_t mail)
{
    mailbox = mail;
    mail_full = 1;
    dsp_run();
}

void dsp_start(const uint16_t* program, unsigned count, unsigned entry, const uint8_t* aram_, const uint16_t* coef)
{
    int i;

    memset(iram, 0, sizeof(iram));
    memset(dram, 0, sizeof(dram));
    memset(hw, 0, sizeof(hw));
    memset(r, 0, sizeof(r));
    memcpy(iram, program, count * 2);
    for (i = 0; i < 4; i++) {
        r[R_WR + i] = 0xFFFF;
    }
    r[R_CR] = 0xFF;
    aram = aram_;
    rom = coef;
    irq = mail_full = acc_stopped = 0;
    pc = (u16) entry;
}
