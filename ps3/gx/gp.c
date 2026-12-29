// The GP thread: decodes the FIFO the SDK's GX library writes, keeps the CP, XF and BP registers, runs display
// lists, and hands draws and EFB operations to the backend. Opcodes and register layout as in Dolphin.
#include "blur.h"
#include "gp.h"

#include <stdint.h>
#include <string.h>

#include <ps3_dolphin.h>

#include <gx_pipe.h>

#include "../os/diag.h"
#include "../os/intr.h"
#include "../os/mem.h"
#include "../os/prof.h"
#include "../os/sync.h"
#include "../os/udplog.h"
#include "fe_shared.h"
#include "fifo.h"

// PE token register, __peReg[7].
#define PE_TOKEN_PADDR 0x0C00100E

#define VTX_SIZE_UNKNOWN 0xFFFF

static GpState state;
static const GpBackend* backend;
static GpStats stats;
// The writes and the VAT at the last draw: draws with no write between them could be one RSX draw.
static u32 draw_writes;
static int draw_vat = -1;

// Ring source when end is NULL, else a display list in memory.
typedef struct Src {
    const u8* p;
    const u8* end;
} Src;

static inline u16 be16(const u8* p)
{
    return (u16) (p[0] << 8 | p[1]);
}

static inline u32 be32(const u8* p)
{
    return (u32) p[0] << 24 | (u32) p[1] << 16 | (u32) p[2] << 8 | p[3];
}

// NULL past the end of a display list.
static inline const u8* take(Src* s, u32 n)
{
    const u8* p;

    if (s->end == NULL) {
        return gp_fifo_take(n);
    }
    if ((u32) (s->end - s->p) < n) {
        return NULL;
    }
    p = s->p;
    s->p += n;
    return p;
}

static void invalidate_vtx_sizes(void)
{
    memset(state.vtx_size, 0xFF, sizeof(state.vtx_size));
}

u32 gp_vertex_size(GpState* s, int vat)
{
    if (s->vtx_size[vat] == VTX_SIZE_UNKNOWN) {
        s->vtx_size[vat] = (u16) gx_vertex_size(s->vcd_lo, s->vcd_hi, s->vat_a[vat], s->vat_b[vat], s->vat_c[vat]);
    }
    return s->vtx_size[vat];
}

u32 gp_list_draws(GpState* s, const u8* p, u32 size, GpListDraw* out, u32 max)
{
    const u8* end = p + size;
    u32 n = 0;

    while (p < end) {
        u8 op = *p++;
        u32 count, bytes;

        if (op == OP_NOP) {
            continue;
        }
        if (!(op & OP_DRAW) || end - p < 2) {
            return 0;
        }
        count = be16(p);
        p += 2;
        bytes = count * gp_vertex_size(s, op & 7);
        if ((u32) (end - p) < bytes) {
            return 0;
        }
        if (bytes != 0) {
            if (n == max) {
                return 0;
            }
            out[n].prim = (op >> 3) & 7;
            out[n].vat = op & 7;
            out[n].count = (u16) count;
            out[n].data = p;
            n++;
        }
        p += bytes;
    }
    return n;
}

// The GpState counters register writes change, in registers over a run of commands (run_regs): on the PPE a value
// stored by one command and loaded again by the next stalls the pipeline (load-hit-store).
typedef struct Gens {
    u32 writes, bp_gen, xf_gen, cp_gen, tev_gen, raster_gen, tex_gen, bp_mask;
} Gens;

static inline void gens_load(Gens* g)
{
    g->writes = state.writes;
    g->bp_gen = state.bp_gen;
    g->xf_gen = state.xf_gen;
    g->cp_gen = state.cp_gen;
    g->tev_gen = state.tev_gen;
    g->raster_gen = state.raster_gen;
    g->tex_gen = state.tex_gen;
    g->bp_mask = state.bp_mask;
}

static inline void gens_store(const Gens* g)
{
    state.writes = g->writes;
    state.bp_gen = g->bp_gen;
    state.xf_gen = g->xf_gen;
    state.cp_gen = g->cp_gen;
    state.tev_gen = g->tev_gen;
    state.raster_gen = g->raster_gen;
    state.tex_gen = g->tex_gen;
    state.bp_mask = g->bp_mask;
}

static inline void cp_write(Gens* g, u8 addr, u32 v)
{
    u32 n = addr & 0xF;

    g->writes++;
    switch (addr & 0xF0) {
    case CP_MATINDEX_A:
        state.matindex_a = v;
        break;
    case CP_MATINDEX_B:
        state.matindex_b = v;
        break;
    case CP_VCD_LO:
        if (state.vcd_lo != v) {
            state.vcd_lo = v;
            g->cp_gen++;
            invalidate_vtx_sizes();
        }
        break;
    case CP_VCD_HI:
        if (state.vcd_hi != v) {
            state.vcd_hi = v;
            g->cp_gen++;
            invalidate_vtx_sizes();
        }
        break;
    case CP_VAT_A:
    case CP_VAT_B:
    case CP_VAT_C:
        if (n < 8) {
            u32* vat = (addr & 0xF0) == CP_VAT_A ? state.vat_a : (addr & 0xF0) == CP_VAT_B ? state.vat_b
                                                                                            : state.vat_c;
            if (vat[n] != v) {
                vat[n] = v;
                g->cp_gen++;
                invalidate_vtx_sizes();
            }
        }
        break;
    case CP_ARRAY_BASE:
        state.array_base[n] = v;
        break;
    case CP_ARRAY_STRIDE:
        state.array_stride[n] = v & 0xFF;
        break;
    }
}

// The caller marks the register dirty (xf_load).
static inline void xf_reg_write(Gens* g, u32 i, u32 v)
{
    // The matrix indices (0x18, 0x19) and the projection (0x20-0x26) feed only the vertices and constants.
    if (state.xf_regs[i] != v && (i < 0x18 || i > 0x26 || (i >= 0x1A && i <= 0x1F))) {
        g->xf_gen++;
        // The texgen count and the texgens' projection bits feed the TEV config.
        if (i >= 0x3F && i <= 0x47) {
            g->tev_gen++;
        }
        // The viewport.
        if (i >= 0x1A && i <= 0x1F) {
            g->raster_gen++;
        }
    }
    state.xf_regs[i] = v;
}

// Sets bits first to last of a dirty bitmap, one store per word.
static inline void mark_dirty(u32* dirty, u32 first, u32 last)
{
    u32 w;

    for (w = first >> 5; w <= last >> 5; w++) {
        u32 lo = w == first >> 5 ? first & 31 : 0, hi = w == last >> 5 ? last & 31 : 31;

        dirty[w] |= (2u << hi) - (1u << lo);
    }
}

// n big-endian words from p, any alignment, to d. With aligned loads: on the PPE a load that crosses a 32-byte
// boundary stalls, and the FIFO's XF words are misaligned as often as not.
static inline __attribute__((always_inline)) void copy_be32(u32* d, const u8* p, u32 n)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    u32 sh = (u32) ((uintptr_t) p & 3) * 8, prev, a, b;
    const u32* w = (const u32*) (p - ((uintptr_t) p & 3));

    if (sh == 0) {
        for (; n != 0; n--) {
            *d++ = *w++;
        }
        return;
    }
    // Two words a turn, fewer moves of the carried word. The last load is of the word that holds the last byte.
    prev = *w++;
    for (; n >= 2; n -= 2, w += 2, d += 2) {
        a = w[0];
        b = w[1];
        d[0] = prev << sh | a >> (32 - sh);
        d[1] = a << sh | b >> (32 - sh);
        prev = b;
    }
    if (n != 0) {
        *d = prev << sh | *w >> (32 - sh);
    }
#else
    for (; n != 0; n--, p += 4) {
        *d++ = be32(p);
    }
#endif
}

// count XF words from p (big-endian, any alignment) from XF address addr on: one write command. Inline, so the
// caller's Gens stays in registers.
static inline __attribute__((always_inline)) void xf_load(Gens* g, u32 addr, const u8* p, u32 count)
{
    u32 first = XF_REG_COUNT, last = 0;

    g->writes++;
    if (addr < XF_MEM_SIZE) {
        u32 n = XF_MEM_SIZE - addr < count ? XF_MEM_SIZE - addr : count;

        copy_be32(&state.xf_mem[addr], p, n);
        // A dirty bit per 4 words.
        mark_dirty(state.xf_mem_dirty, addr >> 2, (addr + n - 1) >> 2);
        state.xf_mem_any = true;
        addr += n;
        p += 4 * n;
        count -= n;
    }
    for (; count != 0; count--, addr++, p += 4) {
        u32 r = addr - XF_REG_BASE;

        if (r < XF_REG_COUNT) {
            xf_reg_write(g, r, be32(p));
            first = r < first ? r : first;
            last = r;
        }
    }
    if (first < XF_REG_COUNT) {
        mark_dirty(state.xf_reg_dirty, first, last);
    }
}

// LOAD_INDX_A-D: XF words from arrays 12-15 (position, normal and texture matrices, lights).
static void load_indexed(Gens* g, u8 op, u32 v)
{
    u32 array = 12 + ((op - OP_LOAD_INDX_A) >> 3);
    u32 index = v >> 16, count = ((v >> 12) & 0xF) + 1, addr = v & 0xFFF;
    const u8* src = OSPhysicalToCached(state.array_base[array] + index * state.array_stride[array]);

    if (src == NULL) {
        stats.bad_addresses++;
        return;
    }
    xf_load(g, addr, src, count);
}

static void finish_work(void)
{
    if (backend->finish != NULL) {
        ps3_diag_at.gp_site = "finish";
        backend->finish(&state);
    }
}

// What of the backend reads each BP register.
enum {
    // The TEV config and values: genmode, indirect stages, orders, stages, the TEV colour and konst registers, fog, the
    // z texture, swap tables and konst selections.
    BC_TEV = 1,
    // The raster state (backend.c's apply_state): the culling in genmode, scissor, line width, depth, blend and alpha test.
    BC_RASTER = 2,
    // The textures (backend.c's tex_reg).
    BC_TEX = 4,
};
static const u8 bp_class[256] = {
    [0x00] = BC_TEV | BC_RASTER, [0x10 ... 0x1F] = BC_TEV,    [0x20 ... 0x22] = BC_RASTER, [0x28 ... 0x2F] = BC_TEV,
    [0x40 ... 0x42] = BC_RASTER, [0x43] = BC_TEV | BC_RASTER, [0x59] = BC_RASTER,          [0x80 ... 0xBF] = BC_TEX,
    [0xC0 ... 0xE7] = BC_TEV,    [0xEE ... 0xF2] = BC_TEV,    [0xF3] = BC_RASTER,          [0xF4 ... 0xFD] = BC_TEV,
};

// Stores a BP write under the mask: its register.
static inline u32 bp_store(Gens* g, u32 v)
{
    u32 reg = v >> 24;
    u32 value = v & 0xFFFFFF;

    g->writes++;
    if (reg == BP_MASK) {
        g->bp_mask = value;
        return reg;
    }
    // The mask applies to the next write only.
    value = (state.bp[reg] & ~g->bp_mask) | (value & g->bp_mask);
    g->bp_mask = 0xFFFFFF;
    // A TEV register write that leaves bp[reg] as it was also leaves its register set as it was.
    if (state.bp[reg] != value) {
        u32 c = bp_class[reg];

        g->bp_gen++;
        g->tev_gen += c & 1;
        g->raster_gen += (c >> 1) & 1;
        g->tex_gen += c >> 2;
    }
    state.bp[reg] = value;
    if (reg - BP_TEV_REGISTER < 8) {
        u32 i = (reg - BP_TEV_REGISTER) >> 1, half = reg & 1;

        if ((value >> 23) & 1) {
            state.tev_konst[i][half] = value;
        } else {
            state.tev_color[i][half] = value;
        }
    }
    return reg;
}

static void bp_write(Gens* g, u32 v)
{
    u32 reg = bp_store(g, v), value = state.bp[reg];

    if (!bp_has_effect(reg)) {
        return;
    }
    // The backend reads the registers and the counters.
    gens_store(g);
    switch (reg) {
    case BP_PE_DONE:
        if ((value & 0xFF) == 2) {
            finish_work();
            ps3_intr_raise(PS3_INTR_PE_FINISH);
        }
        break;
    case BP_PE_TOKEN:
        *ps3_mmio16(PE_TOKEN_PADDR) = (u16) value;
        break;
    case BP_PE_TOKEN_INT:
        finish_work();
        *ps3_mmio16(PE_TOKEN_PADDR) = (u16) value;
        ps3_intr_raise(PS3_INTR_PE_TOKEN);
        break;
    case BP_EFB_COPY:
        if (backend->efb_copy != NULL) {
            ps3_diag_at.gp_site = "EFB copy";
            backend->efb_copy(&state);
        }
        break;
    case BP_LOAD_TLUT1:
        if (backend->tlut_load != NULL) {
            ps3_diag_at.gp_site = "TLUT load";
            backend->tlut_load(&state);
        }
        break;
    case BP_TEX_INVALIDATE:
        if (backend->tex_invalidate != NULL) {
            backend->tex_invalidate(&state);
        }
        break;
    }
}

static void run_list(u32 paddr, u32 size);

// Copies posted (GX thread) and made (GP thread); copy_waiting with the SEQ_CST pair as fifo.c's cons_waiting.
static u32 copies_posted;
static u32 copies_done;
static int copy_waiting;
static PsMutex copy_lock = PS_MUTEX_INIT;
static PsCond copy_cond = PS_COND_INIT;

static void copy_done(void)
{
    __atomic_store_n(&copies_done, copies_done + 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&copy_waiting, __ATOMIC_SEQ_CST)) {
        ps_mutex_lock(&copy_lock);
        ps_cond_broadcast(&copy_cond);
        ps_mutex_unlock(&copy_lock);
    }
}

static void run_copy(u32 dst_paddr, u32 size, const void* src)
{
    void* dst = OSPhysicalToCached(dst_paddr);

    ps3_diag_at.gp_site = "copy";
    if (dst != NULL) {
        memcpy(dst, src, size);
        if (backend->mem_changed != NULL) {
            backend->mem_changed(&state, dst_paddr, size);
        }
    } else {
        stats.bad_addresses++;
    }
    copy_done();
}

static bool reader_on, reader_failed;
bool gp_list_unseen;
u32 gp_list_ask;

// Between two commands, with the game waiting (gp_use_reader).
static void run_reader(bool on)
{
    static FeRegisters r;
    int i;

    memset(&r, 0, sizeof(r));
    memcpy(r.bp, state.bp, sizeof(r.bp));
    memcpy(r.slots, state.bp, sizeof(state.bp));
    for (i = 0; i < 8; i++) {
        r.slots[256 + i] = state.tev_color[i >> 1][i & 1];
        r.slots[264 + i] = state.tev_konst[i >> 1][i & 1];
        r.cp[CP_VAT_A + i] = state.vat_a[i];
        r.cp[CP_VAT_B + i] = state.vat_b[i];
        r.cp[CP_VAT_C + i] = state.vat_c[i];
    }
    for (i = 0; i < 16; i++) {
        r.cp[CP_ARRAY_BASE + i] = state.array_base[i];
        r.cp[CP_ARRAY_STRIDE + i] = state.array_stride[i];
    }
    r.cp[CP_MATINDEX_A] = state.matindex_a;
    r.cp[CP_MATINDEX_B] = state.matindex_b;
    r.cp[CP_VCD_LO] = state.vcd_lo;
    r.cp[CP_VCD_HI] = state.vcd_hi;
    memcpy(r.xf, state.xf_mem, sizeof(state.xf_mem));
    memcpy(&r.xf[XF_MEM_SIZE], state.xf_regs, sizeof(state.xf_regs));
    r.bp_mask = state.bp_mask;
    // The reader applies the mask itself, and sends whole values.
    if (gp_fifo_set_reader(on ? &r : NULL)) {
        reader_on = on;
        if (on) {
            state.bp_mask = 0xFFFFFF;
        }
    } else {
        reader_failed = true;
        ps3_log("gp: the command reader does not answer\n");
    }
    copy_done();
}

// The register commands whole in [p, end) in one pass, up to another command, a BP write with an effect or
// GP_FIFO_RELEASE_STEP bytes: the position after them.
static const u8* run_regs(const u8* p, const u8* end)
{
    const u8* stop = (u32) (end - p) > GP_FIFO_RELEASE_STEP ? p + GP_FIFO_RELEASE_STEP : end;
    u32 n = 0;
    u8 op = 0;
    Gens g;

    gens_load(&g);
    while (p < stop) {
        u8 next = *p;

        if (next == OP_LOAD_BP) {
            if (end - p < 5 || bp_has_effect(p[1])) {
                break;
            }
            bp_store(&g, be32(p + 1));
            p += 5;
        } else if (next == OP_LOAD_XF) {
            u32 head, count;

            if (end - p < 5) {
                break;
            }
            head = be32(p + 1);
            count = (head >> 16) + 1;
            if ((u32) (end - p) - 5 < 4 * count) {
                break;
            }
            xf_load(&g, head & 0xFFFF, p + 5, count);
            p += 5 + 4 * count;
        } else if (next == OP_LOAD_CP) {
            if (end - p < 6) {
                break;
            }
            cp_write(&g, p[1], be32(p + 2));
            p += 6;
        } else if (next == OP_NOP || next == OP_METRICS || next == OP_INVL_VC) {
            p++;
        } else {
            break;
        }
        op = next;
        n++;
    }
    if (n != 0) {
        gens_store(&g);
        stats.commands += n;
        ps3_diag.gp_op = op;
        ps3_diag_at.gp_site = "commands";
    }
    return p;
}

// Runs one command, or a run of register commands. Returns false at the end of a display list or on a truncated one.
static bool run_command(Src* s, bool in_list)
{
    const u8* p;
    u8 op;
    Gens g;

    if (s->end == NULL) {
        p = run_regs(gp_fifo_rp, gp_fifo_avail);
        if (p != gp_fifo_rp) {
            gp_fifo_rp = p;
            return true;
        }
    } else {
        p = run_regs(s->p, s->end);
        if (p != s->p) {
            s->p = p;
            return true;
        }
    }
    if ((p = take(s, 1)) == NULL) {
        return false;
    }
    op = p[0];
    ps3_diag.gp_op = op;
    ps3_diag_at.gp_site = "commands";
    stats.commands++;
    if (op & OP_DRAW) {
        int vat = op & 7;
        u32 count, size;

        if ((p = take(s, 2)) == NULL) {
            return false;
        }
        count = be16(p);
        size = gp_vertex_size(&state, vat);
        if (count == 0 || size == 0) {
            return true;
        }
        if ((p = take(s, count * size)) == NULL) {
            return false;
        }
        stats.draws++;
        stats.vertices += count;
        if (state.writes == draw_writes && vat == draw_vat) {
            ps3_prof.batchable++;
        }
        draw_writes = state.writes;
        draw_vat = vat;
        ps3_diag_at.gp_site = "draw";
        backend->draw(&state, (op >> 3) & 7, vat, count, p);
        return true;
    }
    switch (op) {
    case OP_NOP:
    case OP_METRICS:
    case OP_INVL_VC:
        break;
    case OP_LOAD_CP:
        if ((p = take(s, 5)) == NULL) {
            return false;
        }
        gens_load(&g);
        cp_write(&g, p[0], be32(p + 1));
        gens_store(&g);
        break;
    case OP_LOAD_XF: {
        u32 head, count;

        if ((p = take(s, 4)) == NULL) {
            return false;
        }
        head = be32(p);
        count = (head >> 16) + 1;
        if ((p = take(s, 4 * count)) == NULL) {
            return false;
        }
        gens_load(&g);
        xf_load(&g, head & 0xFFFF, p, count);
        gens_store(&g);
        break;
    }
    case OP_LOAD_INDX_A:
    case OP_LOAD_INDX_A + 0x08:
    case OP_LOAD_INDX_A + 0x10:
    case OP_LOAD_INDX_D:
        if ((p = take(s, 4)) == NULL) {
            return false;
        }
        gens_load(&g);
        load_indexed(&g, op, be32(p));
        gens_store(&g);
        break;
    case OP_CALL_DL: {
        u32 addr, size;

        if ((p = take(s, 8)) == NULL) {
            return false;
        }
        addr = be32(p);
        size = be32(p + 4);
        // The GameCube does not nest display lists.
        if (!in_list) {
            run_list(addr, size);
            gp_list_unseen = false;
            gp_list_ask = 0;
        }
        break;
    }
    case OP_LOAD_BP:
        if ((p = take(s, 4)) == NULL) {
            return false;
        }
        gens_load(&g);
        bp_write(&g, be32(p));
        gens_store(&g);
        break;
    case OP_PS3_READER:
        if ((p = take(s, 1)) == NULL) {
            return false;
        }
        run_reader(p[0] != 0);
        break;
    case OP_PS3_ASK:
        if ((p = take(s, 4)) == NULL) {
            return false;
        }
        gp_list_ask = be32(p);
        break;
    case OP_PS3_UNSEEN:
        gp_list_unseen = true;
        break;
    case OP_PS3_SCENE_END:
        if ((p = take(s, 1)) == NULL) {
            return false;
        }
        if (backend->scene_end != NULL) {
            ps3_diag_at.gp_site = "scene end";
            backend->scene_end(&state, p[0]);
        }
        break;
    case OP_PS3_OWNER:
        if ((p = take(s, 1)) == NULL) {
            return false;
        }
        if (backend->owner != NULL) {
            ps3_diag_at.gp_site = "owner";
            backend->owner(&state, p[0]);
        }
        break;
    case OP_PS3_WIPE:
        if ((p = take(s, 4)) == NULL) {
            return false;
        }
        if (backend->wipe != NULL) {
            ps3_diag_at.gp_site = "wipe";
            backend->wipe(&state, be32(p));
        }
        break;
    case OP_PS3_VEIL:
        if ((p = take(s, 1)) == NULL) {
            return false;
        }
        if (backend->veil != NULL) {
            ps3_diag_at.gp_site = "veil";
            backend->veil(&state, p[0] != 0);
        }
        break;
    case OP_PS3_GLOW:
        if ((p = take(s, 25)) == NULL) {
            return false;
        }
        if (backend->glow != NULL) {
            float bounds[6];

            memcpy(bounds, p + 1, sizeof(bounds));
            ps3_diag_at.gp_site = "glow";
            backend->glow(&state, p[0], bounds);
        }
        break;
    case OP_PS3_MEM_CHANGED:
        if ((p = take(s, 8)) == NULL) {
            return false;
        }
        if (backend->mem_changed != NULL) {
            ps3_diag_at.gp_site = "memory changed";
            backend->mem_changed(&state, be32(p), be32(p + 4));
        }
        break;
    case OP_PS3_COPY:
        if ((p = take(s, 16)) == NULL) {
            return false;
        }
        run_copy(be32(p), be32(p + 4), (const void*) (uintptr_t) ((u64) be32(p + 8) << 32 | be32(p + 12)));
        break;
    default:
        // An unknown opcode loses the stream position, as on the GameCube; count it and go on.
        stats.unknown_opcodes++;
        break;
    }
    return true;
}

static void run_list(u32 paddr, u32 size)
{
    Src s;

    s.p = OSPhysicalToCached(paddr);
    if (s.p == NULL) {
        stats.bad_addresses++;
        return;
    }
    s.end = s.p + size;
    stats.display_lists++;
    if (backend->call_list != NULL) {
        ps3_diag_at.gp_site = "display list";
        if (backend->call_list(&state, paddr, s.p, size, &stats.draws, &stats.vertices)) {
            return;
        }
    }
    while (run_command(&s, true)) {
    }
}

static volatile int present_pending;
static volatile u32 present_xfb;

// GP thread only.
static void run_present(void)
{
    if (__atomic_exchange_n(&present_pending, 0, __ATOMIC_ACQ_REL) && backend->present != NULL) {
        ps3_diag_at.gp_site = "present";
        backend->present(&state, __atomic_load_n(&present_xfb, __ATOMIC_ACQUIRE));
    }
}

void gp_post_present(u32 xfb)
{
    __atomic_store_n(&present_xfb, xfb, __ATOMIC_RELEASE);
    __atomic_store_n(&present_pending, 1, __ATOMIC_RELEASE);
    gp_fifo_kick();
}

static volatile int stop_asked;
static int stopped;
static PsMutex stop_lock = PS_MUTEX_INIT;
static PsCond stop_cond = PS_COND_INIT;

// GP thread: once gp_stop asks, the RSX finishes what it has and the thread waits for the process to end.
static void run_stop(void)
{
    if (!__atomic_load_n(&stop_asked, __ATOMIC_ACQUIRE)) {
        return;
    }
    ps3_diag_at.gp_site = "stop";
    if (backend->finish != NULL) {
        backend->finish(&state);
    }
    if (backend->stop != NULL) {
        backend->stop();
    }
    ps_mutex_lock(&stop_lock);
    stopped = 1;
    ps_cond_broadcast(&stop_cond);
    for (;;) {
        ps_cond_wait(&stop_cond, &stop_lock);
    }
}

static void run_idle(void)
{
    run_present();
    run_stop();
}

void gp_stop(void)
{
    const char* self = ps_thread_name();
    int i;

    if (backend == NULL || (self != NULL && strcmp(self, "GP") == 0)) {
        return;
    }
    __atomic_store_n(&stop_asked, 1, __ATOMIC_RELEASE);
    gp_fifo_kick();
    ps_mutex_lock(&stop_lock);
    for (i = 0; i < 20 && !stopped; i++) {
        ps_cond_timedwait(&stop_cond, &stop_lock, 100000);
    }
    ps_mutex_unlock(&stop_lock);
    ps3_log("gp: %s\n", stopped ? "stopped, the RSX is idle" : "did not stop in 2 s");
}

void gp_post_mem_changed(const void* p, u32 size)
{
    u32 paddr = OSCachedToPhysical((void*) p);

    __GXPipe_u8(OP_PS3_MEM_CHANGED);
    __GXPipe_u32(paddr);
    __GXPipe_u32(size);
}

void ps3_gx_scene_end(void)
{
    __GXPipe_u8(OP_PS3_SCENE_END);
    __GXPipe_u8((u8) blur_picture());
}

void ps3_gx_owner(int who)
{
    static bool told;

    // The end of what was told, too, if the blur goes off in between.
    if (blur_owned() || (told && who == PS3_GX_COURSE)) {
        told = who != PS3_GX_COURSE;
        __GXPipe_u8(OP_PS3_OWNER);
        __GXPipe_u8((u8) (who < PS3_GX_FLAT ? who + 1 : BLUR_FLAT));
    }
}

void ps3_gx_wipe(u32 argb)
{
    __GXPipe_u8(OP_PS3_WIPE);
    __GXPipe_u32(argb);
}

void ps3_gx_veil(int on)
{
    __GXPipe_u8(OP_PS3_VEIL);
    __GXPipe_u8((u8) on);
}

void ps3_gx_glow(int step, const f32* bounds)
{
    int i;

    __GXPipe_u8(OP_PS3_GLOW);
    __GXPipe_u8((u8) step);
    for (i = 0; i < 6; i++) {
        __GXPipe_f32(bounds != NULL ? bounds[i] : 0.0f);
    }
}

u32 gp_post_copy(void* dst, const void* src, u32 size)
{
    u64 s = (u64) (uintptr_t) src;

    __GXPipe_u8(OP_PS3_COPY);
    __GXPipe_u32(OSCachedToPhysical(dst));
    __GXPipe_u32(size);
    __GXPipe_u32((u32) (s >> 32));
    __GXPipe_u32((u32) s);
    return ++copies_posted;
}

bool gp_use_reader(bool on)
{
    if (on != reader_on && (!on || (!reader_failed && gp_fifo_reader()))) {
        __GXPipe_u8(OP_PS3_READER);
        __GXPipe_u8(on);
        gp_wait_copy(++copies_posted);
        ps3_log("gp: %s reads the commands\n", reader_on ? "an SPU" : "the GP thread");
    }
    return reader_on;
}

void gp_wait_copy(u32 n)
{
    if ((s32) (__atomic_load_n(&copies_done, __ATOMIC_SEQ_CST) - n) >= 0) {
        return;
    }
    // An unpublished copy would never run.
    __GXPipeFlush();
    ps_mutex_lock(&copy_lock);
    __atomic_store_n(&copy_waiting, 1, __ATOMIC_SEQ_CST);
    while ((s32) (__atomic_load_n(&copies_done, __ATOMIC_SEQ_CST) - n) < 0) {
        ps_cond_wait(&copy_cond, &copy_lock);
    }
    __atomic_store_n(&copy_waiting, 0, __ATOMIC_SEQ_CST);
    ps_mutex_unlock(&copy_lock);
}

// A/B: the GP thread below the main thread (1100), so the other port threads' wakeups take the GP's hardware
// thread, not main's.
#define GP_PRIORITY 1001
#define GP_PRIORITY_LOW 1200

static void gp_main(void* arg)
{
    Src ring = { NULL, NULL };
    unsigned low = 0;

    ps3_log("gp: thread running\n");
    for (;;) {
        if ((ps3_diag.gx_ab & 134217728) != low) {
            low = ps3_diag.gx_ab & 134217728;
            ps3_log("gp: priority %d: %d\n", low ? GP_PRIORITY_LOW : GP_PRIORITY,
                    ps_thread_set_priority(low ? GP_PRIORITY_LOW : GP_PRIORITY));
        }
        run_command(&ring, false);
        gp_fifo_release_step();
        if (__atomic_load_n(&present_pending, __ATOMIC_RELAXED)) {
            run_present();
        }
        if (__atomic_load_n(&stop_asked, __ATOMIC_RELAXED)) {
            run_stop();
        }
    }
}

void gp_init(const GpBackend* b, u32 ring_size)
{
    if (backend != NULL) {
        return;
    }
    backend = b;
    state.bp_mask = 0xFFFFFF;
    invalidate_vtx_sizes();
    ps3_log("gp: ring of %u bytes\n", ring_size);
    gp_fifo_init(ring_size);
    gp_fifo_set_idle_work(run_idle);
    // It rests until gp_use_reader, but is ready then.
    gp_fifo_reader();
    ps3_log("gp: ring ready, starting the GP thread\n");
    ps3_log("gp: thread start returned %d\n", ps_thread_start(gp_main, NULL, "GP"));
}

GpState* gp_get_state(void)
{
    return &state;
}

void gp_get_stats(GpStats* out)
{
    *out = stats;
}
