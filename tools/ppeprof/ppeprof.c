// QEMU plugin (qemu-ppc64 8.x, user mode): an estimate of what the Cell's PPE spends on each instruction of the host
// game build. An in-order core with one instruction a cycle: register latencies, load-hit-store, 32 KB L1 caches and a
// 512 KB L2 for each thread, a branch predictor of 4096 counters, slow divides, square roots and microcoded instructions.
// No second hardware thread and no dual issue, so it ranks code; it does not predict times.
//
// -plugin ppeprof.so,start=<hex>,stop=<hex>,gp=<hex>,out=<file>: the addresses of three marker functions (nm). Counting
// starts when the main thread runs start and the file is written when it runs stop; gp marks the GP thread.
// Lines out: thread pc runs cycles dep lhs l1 l2 icache branch (all from dep on: cycles lost to each, part of cycles).
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

enum { LINE = 7, L1_SETS = 64, L1_WAYS = 4, L2_SETS = 512, L2_WAYS = 8, I1_SETS = 128, I1_WAYS = 2, STORES = 16, MAX_CPU = 64 };
// Cycles. Loads, integer results and float results as in the Cell handbook; the rest rounded from measurements.
enum { LAT_INT = 2, LAT_LOAD = 5, LAT_FP = 10, LAT_MUL = 9, COST_FDIV = 70, COST_FSQRT = 80, COST_DIV = 60, COST_UCODE = 11,
       COST_LHS = 40, COST_L1 = 30, COST_L2 = 400, LHS_WINDOW = 40, COST_MISS = 23, PREDICTORS = 4096 };
enum { NONE = 0xFF, FPR = 32, CR = 64, LR = 65, CTR = 66, VR = 67, REGS = 100 };

typedef struct Insn {
    uint64_t pc;
    uint8_t src[4], dst, dst2, lat, block;
    uint8_t branch; // 1: conditional, 2: to CTR
    struct {
        uint64_t runs, cycles, dep, lhs, l1, l2, ic, br;
    } n[2];
    struct Insn* next;
} Insn;

typedef struct Cpu {
    uint64_t now, ready[REGS];
    uint64_t l1[L1_SETS][L1_WAYS], l2[L2_SETS][L2_WAYS], i1[I1_SETS][I1_WAYS], iline;
    uint8_t taken[PREDICTORS];
    uint32_t history;
    struct {
        uint64_t at, addr;
        uint32_t size;
    } st[STORES];
    uint32_t nst;
    Insn* last;
} Cpu;

static uint64_t pc_start, pc_stop, pc_gp;
static char out_path[512];
static unsigned cpu_main = ~0u, cpu_gp = ~0u;
static volatile bool on;
static Cpu cpus[2];
#define BUCKETS 65536
static Insn* table[BUCKETS];

static int role_of(unsigned cpu)
{
    return !on ? -1 : cpu == cpu_main ? 0 : cpu == cpu_gp ? 1 : -1;
}

// Which registers an instruction reads and writes, near enough to time it.
static void decode(Insn* in, uint32_t w)
{
    uint32_t op = w >> 26, d = (w >> 21) & 31, a = (w >> 16) & 31, b = (w >> 11) & 31, c = (w >> 6) & 31;
    uint32_t xo = (w >> 1) & 1023;
    uint8_t ra0 = a ? a : NONE;

    memset(in->src, NONE, 4);
    in->dst = in->dst2 = NONE;
    in->lat = LAT_INT;
    in->block = 1;
#define SRC(x, y, z) (in->src[0] = (uint8_t) (x), in->src[1] = (uint8_t) (y), in->src[2] = (uint8_t) (z))
    if (op == 16 || (op == 19 && (xo == 16 || xo == 528))) {
        in->branch = op == 19 && xo == 528 ? 2 : (d & 20) != 20;
        SRC(op == 19 ? (xo == 16 ? LR : CTR) : NONE, (d & 16) ? NONE : CR, NONE);
    } else if (op == 18) {
    } else if (op == 7) {
        SRC(a, NONE, NONE), in->dst = d, in->lat = LAT_MUL;
    } else if (op == 10 || op == 11) {
        SRC(a, NONE, NONE), in->dst = CR;
    } else if (op == 14 || op == 15 || op == 8 || op == 12 || op == 13) {
        SRC(ra0, NONE, NONE), in->dst = d;
    } else if (op >= 20 && op <= 30) {
        SRC(d, op == 23 ? b : NONE, op == 20 ? a : NONE), in->dst = a;
        if (op == 23) {
            in->block = COST_UCODE;
        }
        if (w & 1 || op == 28 || op == 29) {
            in->dst2 = CR;
        }
    } else if (op >= 32 && op < 48) {
        bool st = op >= 36 && op != 40 && op != 41 && op != 42 && op != 43 && op != 46;
        SRC(ra0, st ? d : NONE, NONE);
        in->dst = st ? NONE : d;
        in->dst2 = (op & 1) && op < 46 ? a : NONE;
        in->lat = LAT_LOAD;
    } else if (op >= 48 && op < 56) {
        bool st = op >= 52;
        SRC(ra0, st ? FPR + d : NONE, NONE);
        in->dst = st ? NONE : FPR + d;
        in->dst2 = (op & 1) ? a : NONE;
        in->lat = LAT_LOAD + 2;
    } else if (op == 58 || op == 62) {
        SRC(ra0, op == 62 ? d : NONE, NONE);
        in->dst = op == 62 ? NONE : d;
        in->dst2 = (w & 3) == 1 ? a : NONE;
        in->lat = LAT_LOAD;
    } else if (op == 59 || op == 63) {
        uint32_t x5 = (w >> 1) & 31;
        SRC(FPR + a, FPR + b, x5 >= 23 || x5 == 25 ? FPR + c : NONE);
        in->dst = FPR + d;
        in->lat = LAT_FP;
        if (x5 == 18) {
            in->block = COST_FDIV;
        } else if (x5 == 22) {
            in->block = COST_FSQRT;
        } else if (op == 63 && x5 < 16) {
            in->src[0] = NONE;
            if (xo == 0 || xo == 32) {
                in->src[0] = (uint8_t) (FPR + a), in->dst = CR;
            }
        }
    } else if (op == 31) {
        switch (xo) {
        case 0: case 32:
            SRC(a, b, NONE), in->dst = CR;
            break;
        case 19:
            SRC(CR, NONE, NONE), in->dst = d;
            break;
        case 144:
            SRC(d, NONE, NONE), in->dst = CR, in->block = COST_UCODE;
            break;
        case 339:
            SRC((w >> 16 & 31) == 8 ? LR : CTR, NONE, NONE), in->dst = d;
            break;
        case 467:
            SRC(d, NONE, NONE), in->dst = (w >> 16 & 31) == 8 ? LR : CTR;
            break;
        case 24: case 27: case 536: case 539: case 792: case 794: // shifts by a register
            SRC(d, b, NONE), in->dst = a, in->block = COST_UCODE;
            break;
        case 235: case 233: case 75: case 11: case 73: case 9:
            SRC(a, b, NONE), in->dst = d, in->lat = LAT_MUL;
            break;
        case 491: case 459: case 489: case 457:
            SRC(a, b, NONE), in->dst = d, in->block = COST_DIV;
            break;
        case 28: case 60: case 124: case 284: case 316: case 412: case 444: case 476: case 26: case 58: case 922: case 954:
        case 986: case 824: case 826: case 827:
            SRC(d, xo == 26 || xo == 58 || xo >= 824 ? NONE : b, NONE), in->dst = a;
            break;
        case 535: case 567: case 599: case 631: // lfsx, lfdx
            SRC(ra0, b, NONE), in->dst = FPR + d, in->lat = LAT_LOAD + 2;
            break;
        case 663: case 695: case 727: case 759: case 983: // stfsx, stfdx, stfiwx
            SRC(ra0, b, FPR + d);
            break;
        case 7: case 39: case 71: case 103: case 359: case 6: case 38:
            SRC(ra0, b, NONE), in->dst = (uint8_t) (VR + d), in->lat = LAT_LOAD + 2;
            break;
        case 135: case 167: case 199: case 231: case 487:
            SRC(ra0, b, VR + d);
            break;
        case 151: case 183: case 215: case 247: case 407: case 439: case 149: case 181: case 662: case 918: case 150: case 214:
            SRC(ra0, b, d);
            break;
        case 598: // sync
            in->block = 30;
            break;
        case 23: case 55: case 87: case 119: case 279: case 311: case 343: case 375: case 341: case 21: case 53: case 20:
        case 84: case 534: case 790:
            in->lat = LAT_LOAD; /* fall through */
        default:
            SRC(ra0, b, NONE), in->dst = d;
        }
        if ((w & 1) && in->dst2 == NONE && in->dst != CR) {
            in->dst2 = CR;
        }
    } else if (op == 4) {
        SRC(VR + a, VR + b, (w & 63) >= 32 ? VR + c : NONE), in->dst = (uint8_t) (VR + d);
        in->lat = (w & 63) == 46 || (w & 63) == 47 || (w & 2047) == 10 || (w & 2047) == 74 ? 12 : 4;
    }
}

static bool touch(uint64_t* set, int ways, uint64_t line)
{
    int i, k;

    for (i = 0; i < ways; i++) {
        if (set[i] == line) {
            break;
        }
    }
    k = i < ways ? i : ways - 1;
    memmove(set + 1, set, (size_t) k * sizeof(*set));
    set[0] = line;
    return i < ways;
}

static void insn_exec(unsigned cpu, void* p)
{
    int r = role_of(cpu), i;
    Insn* in = p;
    uint64_t at, start, line;
    Cpu* c;

    if (r < 0) {
        return;
    }
    c = &cpus[r];
    if (c->last != NULL && c->last->branch != 0) {
        Insn* br = c->last;
        uint8_t* t = &c->taken[((br->pc >> 2) ^ c->history) % PREDICTORS];
        bool taken = in->pc != br->pc + 4;

        // Nothing predicts a branch to CTR.
        if (br->branch == 2 ? taken : taken != (*t >= 2)) {
            c->now += COST_MISS;
            br->n[r].br += COST_MISS;
            br->n[r].cycles += COST_MISS;
        }
        if (br->branch == 1) {
            *t = taken ? (*t < 3 ? *t + 1 : 3) : (*t > 0 ? *t - 1 : 0);
            c->history = (c->history << 1 | taken) & 63;
        }
    }
    start = c->now;
    line = (in->pc >> LINE) + 1;
    if (line != c->iline) {
        c->iline = line;
        if (!touch(c->i1[line % I1_SETS], I1_WAYS, line)) {
            uint32_t lost = touch(c->l2[line % L2_SETS], L2_WAYS, line) ? COST_L1 : COST_L2;

            in->n[r].ic += lost;
            c->now += lost;
        }
    }
    at = c->now;
    for (i = 0; i < 3; i++) {
        if (in->src[i] < REGS && c->ready[in->src[i]] > at) {
            at = c->ready[in->src[i]];
        }
    }
    in->n[r].runs++;
    in->n[r].dep += at - c->now;
    c->now = at + in->block;
    in->n[r].cycles += c->now - start;
    if (in->dst < REGS) {
        c->ready[in->dst] = at + (in->block > 1 ? in->block : in->lat);
    }
    if (in->dst2 < REGS) {
        c->ready[in->dst2] = at + LAT_INT;
    }
    c->last = in;
}

static void mem_access(unsigned cpu, qemu_plugin_meminfo_t info, uint64_t addr, void* p)
{
    int r = role_of(cpu);
    Insn* in = p;
    uint32_t size = 1u << qemu_plugin_mem_size_shift(info), i;
    uint64_t line = (addr >> LINE) + 1, lost = 0;
    Cpu* c;
    bool hit;

    if (r < 0) {
        return;
    }
    c = &cpus[r];
    hit = touch(c->l1[line % L1_SETS], L1_WAYS, line);
    if (qemu_plugin_mem_is_store(info)) {
        // The store queue takes it; a miss costs later, if at all.
        if (!hit) {
            touch(c->l2[line % L2_SETS], L2_WAYS, line);
        }
        i = c->nst++ % STORES;
        c->st[i].at = c->now;
        c->st[i].addr = addr;
        c->st[i].size = size;
        return;
    }
    for (i = 0; i < STORES; i++) {
        if (c->st[i].size != 0 && c->now - c->st[i].at < LHS_WINDOW && addr < c->st[i].addr + c->st[i].size &&
            c->st[i].addr < addr + size) {
            lost = COST_LHS - (c->now - c->st[i].at);
            in->n[r].lhs += lost;
            break;
        }
    }
    if (!hit) {
        if (touch(c->l2[line % L2_SETS], L2_WAYS, line)) {
            in->n[r].l1 += COST_L1;
            lost += COST_L1;
        } else {
            in->n[r].l2 += COST_L2;
            lost += COST_L2;
        }
    }
    if (lost != 0) {
        in->n[r].cycles += lost;
        c->now += lost;
        if (in->dst < REGS) {
            c->ready[in->dst] += lost;
        }
    }
}

static void write_out(void)
{
    FILE* f = fopen(out_path, "w");
    int i, r;
    Insn* in;

    if (f == NULL) {
        return;
    }
    for (i = 0; i < BUCKETS; i++) {
        for (in = table[i]; in != NULL; in = in->next) {
            for (r = 0; r < 2; r++) {
                if (in->n[r].runs != 0) {
                    fprintf(f, "%d %" PRIx64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64
                               " %" PRIu64 " %" PRIu64 "\n", r, in->pc,
                            in->n[r].runs, in->n[r].cycles, in->n[r].dep, in->n[r].lhs, in->n[r].l1, in->n[r].l2,
                            in->n[r].ic, in->n[r].br);
                }
            }
        }
    }
    fclose(f);
}

static void stop_exec(unsigned cpu, void* p)
{
    if (on) {
        on = false;
        write_out();
        fprintf(stderr, "ppeprof: written\n");
        _exit(0);
    }
}

static void start_exec(unsigned cpu, void* p)
{
    if (cpu_main == ~0u) {
        cpu_main = cpu;
        on = true;
        fprintf(stderr, "ppeprof: counting\n");
    }
}

static void gp_exec(unsigned cpu, void* p)
{
    cpu_gp = cpu;
}

static void tb_count(qemu_plugin_id_t id, struct qemu_plugin_tb* tb)
{
    size_t n = qemu_plugin_tb_n_insns(tb), i;
    uint64_t at = qemu_plugin_tb_vaddr(tb);

    if (at == pc_start || at == pc_stop || at == pc_gp) {
        qemu_plugin_register_vcpu_tb_exec_cb(tb, at == pc_start ? start_exec : at == pc_stop ? stop_exec : gp_exec,
                                             QEMU_PLUGIN_CB_NO_REGS, NULL);
    }
    for (i = 0; i < n; i++) {
        struct qemu_plugin_insn* q = qemu_plugin_tb_get_insn(tb, i);
        uint64_t pc = qemu_plugin_insn_vaddr(q);
        Insn* in = table[(pc >> 2) % BUCKETS];

        while (in != NULL && in->pc != pc) {
            in = in->next;
        }
        if (in == NULL) {
            const uint8_t* b = qemu_plugin_insn_data(q);

            in = calloc(1, sizeof(*in));
            in->pc = pc;
            decode(in, (uint32_t) b[0] << 24 | (uint32_t) b[1] << 16 | (uint32_t) b[2] << 8 | b[3]);
            in->next = table[(pc >> 2) % BUCKETS];
            table[(pc >> 2) % BUCKETS] = in;
        }
        qemu_plugin_register_vcpu_insn_exec_cb(q, insn_exec, QEMU_PLUGIN_CB_NO_REGS, in);
        qemu_plugin_register_vcpu_mem_cb(q, mem_access, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, in);
    }
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t* info, int argc, char** argv)
{
    int i;

    for (i = 0; i < argc; i++) {
        if (strncmp(argv[i], "start=", 6) == 0) {
            pc_start = strtoull(argv[i] + 6, NULL, 16);
        } else if (strncmp(argv[i], "stop=", 5) == 0) {
            pc_stop = strtoull(argv[i] + 5, NULL, 16);
        } else if (strncmp(argv[i], "gp=", 3) == 0) {
            pc_gp = strtoull(argv[i] + 3, NULL, 16);
        } else if (strncmp(argv[i], "out=", 4) == 0) {
            snprintf(out_path, sizeof(out_path), "%s", argv[i] + 4);
        }
    }
    if (pc_start == 0 || pc_stop == 0 || out_path[0] == 0) {
        fprintf(stderr, "ppeprof: start, stop and out are needed\n");
        return 1;
    }
    qemu_plugin_register_vcpu_tb_trans_cb(id, tb_count);
    return 0;
}
