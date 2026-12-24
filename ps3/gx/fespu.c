// The command reader: the GX commands of the game's ring to the GP thread's ring, without the register writes that change
// nothing. More than half of them only repeat what the register holds. Between two draws only the last value of a
// register counts, so the writes wait here for the next draw and then go out in one piece. The output is a stream of the
// same commands. Runs on an SPU, or on a thread in the host builds.
#include <string.h>

#include "fe_shared.h"
#include "fe_unseen.h"
#include "gx_regs.h"
#include "vxspu_io.h"

#define LINE 128u
// A window on a stream or a display list. Every command but a draw's vertices fits.
#define WIN (16u << 10)
#define LIST_WIN (4u << 10)
#define OUT_WIN (4u << 10)
#define MAX_COMMAND (WIN / 2)

typedef struct Src {
    uint8_t* buf;
    uint32_t size;       // of buf
    uint32_t pos;        // of the next byte: in the stream, or the address in a list
    uint32_t start, end; // what buf holds; start is a multiple of LINE
    uint32_t limit;      // a list's end
    uint32_t list;
} Src;

static FeShared ppu __attribute__((aligned(128)));
static FeShared spu __attribute__((aligned(128)));
static FeRegisters given __attribute__((aligned(128)));
static uint32_t shared_at;
static FeRegion regions[LINE / sizeof(FeRegion) + 1] __attribute__((aligned(128)));

static uint8_t in_buf[WIN] __attribute__((aligned(128)));
static uint8_t list_buf[LIST_WIN] __attribute__((aligned(128)));
static uint8_t array_buf[2 * LINE] __attribute__((aligned(128)));
static Src in = { in_buf, WIN, 0, 0, 0, 0, 0 };

// The output from out_base (a multiple of OUT_WIN) to out_pos; out_sent of it is in the ring.
static uint8_t out_buf[OUT_WIN] __attribute__((aligned(128)));
static uint32_t out_base, out_pos, out_sent;
// The GP thread has a copy into game memory ahead of it that a list or array could be read from.
static uint32_t copy_open;

// The registers: what the stream has set, what the GP thread has, and which differ or may.
#define BP_SLOTS FE_BP_SLOTS
#define XF_WORDS FE_XF_WORDS
#define XF_GROUPS (XF_WORDS / 4)
static uint32_t bp[256], bp_mask;
static uint32_t bp_want[BP_SLOTS], bp_sent[BP_SLOTS], bp_dirty[BP_SLOTS / 32 + 1];
static uint32_t cp_want[256], cp_sent[256], cp_dirty[8];
static uint32_t xf_want[XF_WORDS] __attribute__((aligned(16))), xf_sent[XF_WORDS] __attribute__((aligned(16)));
static uint32_t xf_dirty[XF_GROUPS / 32 + 1];
static uint32_t any_dirty;
static uint16_t vtx_size[8];
static uint32_t vtx_known;
static uint32_t format[8], format_known;
static FeView view;
static uint32_t view_known;

_Static_assert(XF_WORDS % 4 == 0, "the XF registers end with a group");

static inline uint32_t be16(const uint8_t* p)
{
    return (uint32_t) p[0] << 8 | p[1];
}

static inline uint32_t be32(const uint8_t* p)
{
    uint32_t v;

    memcpy(&v, p, 4);
    return v;
}

static inline uint32_t least(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

// Output.

// Each look at the shared lines takes them from the PPU's cache: not all the time.
static void idle(void)
{
    load_end(&spu.load);
    vxio_wait_us(2);
    spu.idle_us += 2;
}

static void read_shared(void)
{
    vxio_get(&ppu, shared_at, LINE);
}

// Puts what is written into the ring, then its new position.
static void publish_output(void)
{
    if (out_pos != out_sent) {
        // Whole lines. The bytes after out_pos are not the GP thread's yet: it has given them back.
        uint32_t from = out_sent & ~(LINE - 1), to = (out_pos + LINE - 1) & ~(LINE - 1);

        while (to - ppu.out_tail > ppu.out_size) {
            read_shared();
            if (to - ppu.out_tail > ppu.out_size) {
                idle();
            }
        }
        load_begin();
        vxio_put(out_buf + (from - out_base), ppu.out_ea + (from & (ppu.out_size - 1)), to - from);
        out_sent = out_pos;
    }
    spu.out_head = out_pos;
    vxio_put(&spu.in_tail, shared_at + LINE, LINE);
}

// The same with the position in the game's stream. Not from put: with the last registers half sent, the GP thread would take
// them for all there is, and sleep for good.
static void publish(void)
{
    spu.in_tail = in.pos;
    publish_output();
}

static void put(const void* data, uint32_t n)
{
    const uint8_t* p = data;

    while (n != 0) {
        uint32_t at = out_pos - out_base, k = least(n, OUT_WIN - at);

        memcpy(out_buf + at, p, k);
        out_pos += k;
        p += k;
        n -= k;
        if (at + k == OUT_WIN) {
            publish_output();
            out_base = out_pos;
        }
    }
}

// Registers.

static inline void set_bit(uint32_t* map, uint32_t i)
{
    map[i >> 5] |= 0x80000000u >> (i & 31);
}

static void send_cp(void)
{
    uint32_t w;

    for (w = 0; w < 8; w++) {
        uint32_t bits = cp_dirty[w];

        cp_dirty[w] = 0;
        while (bits != 0) {
            uint32_t b = __builtin_clz(bits), i = w * 32 + b, v = cp_want[i];

            bits &= ~(0x80000000u >> b);
            if (cp_sent[i] != v) {
                uint8_t c[6] = { OP_LOAD_CP, i, v >> 24, v >> 16, v >> 8, v };

                put(c, 6);
                cp_sent[i] = v;
                spu.kept++;
            }
        }
    }
}

// The XF words [first, first + n): memory, or registers, never both.
static void send_xf_run(uint32_t first, uint32_t n)
{
    uint32_t addr = first < XF_MEM_SIZE ? first : first - XF_MEM_SIZE + XF_REG_BASE, count = n - 1;
    uint8_t c[5] = { OP_LOAD_XF, count >> 8, count, addr >> 8, addr };

    put(c, 5);
    put(&xf_want[first], 4 * n);
    memcpy(&xf_sent[first], &xf_want[first], 4 * n);
    spu.kept++;
}

static void send_xf(void)
{
    uint32_t w, first = 0, end = 0; // the open run, in words

    for (w = 0; w < sizeof(xf_dirty) / 4; w++) {
        uint32_t bits = xf_dirty[w];

        xf_dirty[w] = 0;
        while (bits != 0) {
            uint32_t b = __builtin_clz(bits), g = w * 32 + b, a = 4 * g, z = a + 4;

            bits &= ~(0x80000000u >> b);
            // Only the words that changed: a register beside them may cost the GP thread work.
            while (a < z && xf_want[a] == xf_sent[a]) {
                a++;
            }
            if (a == z) {
                continue;
            }
            while (xf_want[z - 1] == xf_sent[z - 1]) {
                z--;
            }
            // A command with its 5 bytes is worth no more than the two words between runs.
            if (end != 0 && a - end < 2 && z - first <= 256 && (first < XF_MEM_SIZE) == (z <= XF_MEM_SIZE) &&
                (a == end || first < XF_MEM_SIZE)) {
                end = z;
                continue;
            }
            if (end != 0) {
                send_xf_run(first, end - first);
            }
            first = a;
            end = z;
        }
    }
    if (end != 0) {
        send_xf_run(first, end - first);
    }
}

static void send_bp_value(uint32_t reg, uint32_t v)
{
    uint8_t c[5] = { OP_LOAD_BP, reg, v >> 16, v >> 8, v };

    put(c, 5);
    spu.kept++;
}

static void send_bp(void)
{
    uint32_t w;

    for (w = 0; w < sizeof(bp_dirty) / 4; w++) {
        uint32_t bits = bp_dirty[w];

        bp_dirty[w] = 0;
        while (bits != 0) {
            uint32_t b = __builtin_clz(bits), i = w * 32 + b;

            bits &= ~(0x80000000u >> b);
            if (bp_want[i] != bp_sent[i]) {
                send_bp_value(i < 256 ? i : BP_TEV_REGISTER + (i & 7), bp_want[i]);
                bp_sent[i] = bp_want[i];
            }
        }
    }
}

// The GP thread then has every register as the stream has it.
static void send_registers(void)
{
    if (any_dirty) {
        any_dirty = 0;
        send_cp();
        send_xf();
        send_bp();
    }
}

static void bp_write(uint32_t v)
{
    uint32_t reg = v >> 24, value = v & 0xFFFFFF, slot = reg;

    spu.commands++;
    if (reg == BP_MASK) {
        bp_mask = value;
        return;
    }
    // The mask applies to the next write only.
    value = (bp[reg] & ~bp_mask) | (value & bp_mask);
    bp_mask = 0xFFFFFF;
    bp[reg] = value;
    if (bp_has_effect(reg)) {
        send_registers();
        send_bp_value(reg, value);
        return;
    }
    if (reg - BP_TEV_REGISTER < 8) {
        slot = 256 + 8 * (value >> 23) + (reg - BP_TEV_REGISTER);
    }
    view_known &= reg != BP_SCISSOR_0 && reg != BP_SCISSOR_1;
    bp_want[slot] = value;
    set_bit(bp_dirty, slot);
    any_dirty = 1;
}

static void cp_write(uint32_t addr, uint32_t v)
{
    uint32_t kind = addr & 0xF0;

    spu.commands++;
    switch (kind) {
    case CP_MATINDEX_A:
    case CP_MATINDEX_B:
        addr = kind;
        break;
    case CP_VCD_LO:
    case CP_VCD_HI:
        addr = kind;
        vtx_known = format_known = 0;
        break;
    case CP_VAT_A:
    case CP_VAT_B:
    case CP_VAT_C:
        if (addr & 8) {
            return;
        }
        vtx_known = format_known = 0;
        break;
    case CP_ARRAY_BASE:
        break;
    case CP_ARRAY_STRIDE:
        v &= 0xFF;
        break;
    default:
        return;
    }
    cp_want[addr] = v;
    set_bit(cp_dirty, addr);
    any_dirty = 1;
}

static void xf_words(uint32_t first, const uint8_t* p, uint32_t n)
{
    uint32_t g;

    view_known &= first + n <= XF_MEM_SIZE;
    memcpy(&xf_want[first], p, 4 * n);
    for (g = first >> 2; g <= (first + n - 1) >> 2; g++) {
        set_bit(xf_dirty, g);
    }
    any_dirty = 1;
}

static void xf_load(uint32_t addr, const uint8_t* p, uint32_t count)
{
    spu.commands++;
    if (addr < XF_MEM_SIZE) {
        uint32_t n = least(XF_MEM_SIZE - addr, count);

        xf_words(addr, p, n);
        addr += n;
        p += 4 * n;
        count -= n;
    }
    if (count != 0 && addr < XF_REG_BASE) {
        uint32_t n = least(XF_REG_BASE - addr, count);

        addr += n;
        p += 4 * n;
        count -= n;
    }
    if (count != 0 && addr - XF_REG_BASE < XF_REG_COUNT) {
        addr -= XF_REG_BASE;
        xf_words(XF_MEM_SIZE + addr, p, least(XF_REG_COUNT - addr, count));
    }
}

static uint32_t vertex_size(uint32_t vat)
{
    if (!((vtx_known >> vat) & 1)) {
        vtx_size[vat] = gx_vertex_size(cp_want[CP_VCD_LO], cp_want[CP_VCD_HI], cp_want[CP_VAT_A + vat],
                                       cp_want[CP_VAT_B + vat], cp_want[CP_VAT_C + vat]);
        vtx_known |= 1u << vat;
    }
    return vtx_size[vat];
}

// Input.

// 0 when the address maps to nothing.
static uint32_t translate(uint32_t paddr)
{
    uint32_t i, turn;

    for (turn = 0; turn < 2; turn++) {
        for (i = 0; i < FE_REGIONS; i++) {
            if (paddr - regions[i].phys < regions[i].size) {
                return regions[i].base + (paddr - regions[i].phys);
            }
        }
        // The game added memory since.
        vxio_get(regions, ppu.regions_ea, LINE);
    }
    return 0;
}

// Before a read of game memory: the GP thread makes the copies into it that the stream has before this.
static void wait_copies(void)
{
    if (!copy_open) {
        return;
    }
    copy_open = 0;
    publish();
    for (read_shared(); ppu.out_tail != out_pos; read_shared()) {
        idle();
    }
    load_begin();
}

// The PPU starts the reader, or stops it. It has read every command, so all of its state is new at a start.
static void turn(Src* s)
{
    if (ppu.turn & 1) {
        vxio_get(&given, ppu.registers_ea, sizeof(given));
        memcpy(bp, given.bp, sizeof(bp));
        memcpy(bp_want, given.slots, sizeof(bp_want));
        memcpy(bp_sent, given.slots, sizeof(bp_sent));
        memcpy(cp_want, given.cp, sizeof(cp_want));
        memcpy(cp_sent, given.cp, sizeof(cp_sent));
        memcpy(xf_want, given.xf, sizeof(xf_want));
        memcpy(xf_sent, given.xf, sizeof(xf_sent));
        bp_mask = given.bp_mask;
        vtx_known = format_known = view_known = 0;
        copy_open = 0;
        s->pos = s->start = s->end = ppu.in_head;
        out_base = out_pos = out_sent = 0;
    }
    spu.done = ppu.turn;
    publish();
}

// The stream's bytes from s->pos on, at least one that buf does not hold yet.
static void read_stream(Src* s)
{
    uint32_t have = s->end, start, end, at, n;
    int waited = 0;

    // What is read so far goes back to the game.
    read_shared();
    if ((ppu.turn & 1) == 0 || ppu.in_head == have) {
        // Nothing more: the GP thread gets all there is meanwhile.
        send_registers();
        publish();
        // The sum goes out with the next output.
        load_end(&spu.load);
        for (;;) {
            read_shared();
            if (ppu.turn != spu.done) {
                load_begin();
                // Again: what the PPU wrote before the turn is there now, which one look at both does not promise.
                read_shared();
                turn(s);
                return;
            }
            if ((spu.done & 1) == 0) {
                vxio_wait_us(200);
                continue;
            }
            if (ppu.in_head != have) {
                break;
            }
            idle();
        }
        load_begin();
        waited = 1;
    }
    if (!waited) {
        publish();
    }
    start = s->pos & ~(LINE - 1);
    end = ppu.in_head - start > s->size ? start + s->size : ppu.in_head;
    for (at = start; (int32_t) (end - at) > 0; at += n) {
        uint32_t off = at & (ppu.in_size - 1);

        n = least((end - at + LINE - 1) & ~(LINE - 1), ppu.in_size - off);
        vxio_get(s->buf + (at - start), ppu.in_ea + off, n);
    }
    s->start = start;
    s->end = end;
}

static void read_list(Src* s)
{
    uint32_t start = s->pos & ~(LINE - 1), n = (s->limit - start + LINE - 1) & ~(LINE - 1);

    n = least(n, s->size);
    vxio_get(s->buf, start, n);
    s->start = start;
    s->end = least(start + n, s->limit);
}

// The next n bytes, at most MAX_COMMAND; NULL past the end of a list.
static inline const uint8_t* peek(Src* s, uint32_t n)
{
    while (s->end - s->pos < n || s->end - s->start < s->pos - s->start) {
        if (s->list) {
            if (s->limit - s->pos < n) {
                return NULL;
            }
            read_list(s);
        } else {
            read_stream(s);
        }
    }
    return s->buf + (s->pos - s->start);
}

static void open_list(Src* s, uint32_t ea, uint32_t size)
{
    s->buf = list_buf;
    s->size = LIST_WIN;
    s->pos = s->start = s->end = ea;
    s->limit = ea + size;
    s->list = 1;
}

// Whether a list has only draws, which the GP thread may have ready.
static int only_draws(uint32_t ea, uint32_t size)
{
    const uint8_t* p;
    Src s;

    open_list(&s, ea, size);
    while ((p = peek(&s, 1)) != NULL) {
        uint32_t op = p[0], bytes;

        if (op == OP_NOP) {
            s.pos++;
            continue;
        }
        if (!(op & OP_DRAW)) {
            return 0;
        }
        if ((p = peek(&s, 3)) == NULL) {
            break;
        }
        bytes = 3 + be16(p + 1) * vertex_size(op & 7);
        if (s.limit - s.pos < bytes) {
            break;
        }
        s.pos += bytes;
    }
    return 1;
}

// Whether something was written to physical [paddr, paddr + size) after stamp, as far as one look can say.
static int written_since(uint32_t paddr, uint32_t size, uint32_t stamp)
{
    static uint32_t page[LINE / 4 + 4] __attribute__((aligned(128)));
    uint32_t first = paddr >> 12, n = ((paddr + size - 1) >> 12) - first + 1, skip = first & 3, i;

    if (n > LINE / 4) {
        return 1;
    }
    vxio_get(page, ppu.pages_ea + 4 * (first - skip), (4 * (skip + n) + 15) & ~15u);
    for (i = skip; i < skip + n; i++) {
        if ((int32_t) (page[i] - stamp) > 0) {
            return 1;
        }
    }
    return 0;
}

// Whether the list has nothing in the picture. Without a box made from what is in memory now: no.
static int unseen(uint32_t paddr, uint32_t size)
{
    static FeBox line[2] __attribute__((aligned(128)));
    const FeBox* b = line;
    uint32_t vat, array, left, out = (1u << FE_SIDES) - 1;

    if (ppu.boxes_ea == 0 || size == 0) {
        return 0;
    }
    vxio_get(line, ppu.boxes_ea + fe_box_slot(paddr, size) * LINE, LINE);
    if (b->paddr != paddr || b->size != size) {
        b++;
        if (b->paddr != paddr || b->size != size) {
            return 0;
        }
    }
    vat = b->stride_vat & 7;
    if (!((format_known >> vat) & 1)) {
        format[vat] = fe_format(cp_want[CP_VCD_LO], cp_want[CP_VCD_HI], cp_want[CP_VAT_A + vat], cp_want[CP_VAT_B + vat],
                                cp_want[CP_VAT_C + vat]);
        format_known |= 1u << vat;
    }
    array = b->base != 0;
    if (b->format != format[vat] || (array && (b->base != cp_want[CP_ARRAY_BASE] ||
                                               b->stride_vat >> 3 != cp_want[CP_ARRAY_STRIDE]))) {
        return 0;
    }
    if (!view_known) {
        fe_view(&view, &xf_want[XF_MEM_SIZE], bp_want[BP_SCISSOR_0], bp_want[BP_SCISSOR_1]);
        view_known = 1;
    }
    for (left = b->matrices; left != 0 && out != 0; left &= left - 1) {
        uint32_t bit = 31 - __builtin_clz(left & -left);
        uint32_t row = bit == 31 ? xf_want[XF_MEM_SIZE + 0x18] & 0x3F : 3 * bit;

        out &= fe_outside(&view, b->center, b->half, &xf_want[4 * row]);
    }
    // The rest only for one that is to go. The game says that it wrote before it writes the call.
    return out != 0 && b->matrices != 0 && b->check == fe_box_check(b) && !written_since(paddr, size, b->stamp) &&
           !(array && written_since(b->read_at, b->read_size, b->stamp));
}

static void run(Src* s);

static void call_list(const uint8_t* command)
{
    uint32_t ea = translate(be32(command + 1)), size = be32(command + 5);
    uint8_t c[9];

    memcpy(c, command, 9);
    if (ea == 0) {
        spu.bad++;
        return;
    }
    wait_copies();
    spu.lists++;
    if (ppu.unseen != FE_UNSEEN_DRAW && unseen(be32(command + 1), size)) {
        spu.unseen_lists++;
        if (ppu.unseen == FE_UNSEEN_DROP) {
            return;
        }
        send_registers();
        put("\x79", 1);
    }
    if (only_draws(ea, size)) {
        send_registers();
        put(c, 9);
    } else {
        // Its commands become the stream's, so that each register write is seen here.
        Src s;

        open_list(&s, ea, size);
        run(&s);
    }
}

// LOAD_INDX_A-D: XF words from arrays 12-15.
static void load_indexed(const uint8_t* command)
{
    uint32_t array = 12 + ((command[0] - OP_LOAD_INDX_A) >> 3), v = be32(command + 1);
    uint32_t ea = translate(cp_want[CP_ARRAY_BASE + array] + (v >> 16) * cp_want[CP_ARRAY_STRIDE + array]);
    uint32_t count = ((v >> 12) & 0xF) + 1;

    if (ea == 0) {
        spu.bad++;
        return;
    }
    wait_copies();
    vxio_get(array_buf, ea & ~15u, ((ea & 15) + 4 * count + 15) & ~15u);
    xf_load(v & 0xFFF, array_buf + (ea & 15), count);
}

// The count and vertices of a draw. False at the end of a list that cuts it short.
static int draw(Src* s, const uint8_t* p)
{
    uint32_t left = 3 + be16(p + 1) * vertex_size(p[0] & 7);

    if (left == 3) {
        s->pos += 3;
        return 1;
    }
    if (s->list && s->limit - s->pos < left) {
        return 0;
    }
    send_registers();
    while (left != 0) {
        uint32_t n;

        p = peek(s, 1);
        n = least(left, s->end - s->pos);
        put(p, n);
        s->pos += n;
        left -= n;
    }
    return 1;
}

// A command of n bytes that the GP thread runs itself.
static const uint8_t* pass(Src* s, uint32_t n)
{
    const uint8_t* p = peek(s, n);

    if (p != NULL) {
        uint8_t c[26];

        memcpy(c, p, n);
        send_registers();
        put(c, n);
    }
    return p;
}

// Every command of s: to the end of a list, or for good.
static void run(Src* s)
{
    const uint8_t* p;
    uint32_t n, i;

    while ((p = peek(s, 1)) != NULL) {
        uint32_t op = p[0];

        if (op & OP_DRAW) {
            if ((p = peek(s, 3)) == NULL || !draw(s, p)) {
                return;
            }
            continue;
        }
        switch (op) {
        case OP_NOP:
        case OP_METRICS:
        case OP_INVL_VC:
            n = 1;
            break;
        case OP_LOAD_BP:
            n = 5;
            if ((p = peek(s, n)) != NULL) {
                bp_write(be32(p + 1));
            }
            break;
        case OP_LOAD_CP:
            n = 6;
            if ((p = peek(s, n)) != NULL) {
                cp_write(p[1], be32(p + 2));
            }
            break;
        case OP_LOAD_XF:
            if ((p = peek(s, 5)) == NULL) {
                return;
            }
            n = 5 + 4 * (be16(p + 1) + 1);
            if (n > (s->list ? LIST_WIN / 2 : MAX_COMMAND)) {
                // No command has this size: the stream is lost, as after an unknown opcode.
                spu.bad++;
                n = 5;
                break;
            }
            if ((p = peek(s, n)) != NULL) {
                xf_load(be16(p + 3), p + 5, (n - 5) / 4);
            }
            break;
        case OP_LOAD_INDX_A:
        case OP_LOAD_INDX_A + 0x08:
        case OP_LOAD_INDX_A + 0x10:
        case OP_LOAD_INDX_D:
            n = 5;
            if ((p = peek(s, n)) != NULL) {
                load_indexed(p);
            }
            break;
        case OP_CALL_DL:
            n = 9;
            // The GameCube does not nest display lists.
            if ((p = peek(s, n)) != NULL && !s->list) {
                call_list(p);
            }
            break;
        case OP_PS3_READER:
            n = 2;
            send_registers();
            // The GP thread goes on by itself: it needs the last write of the registers that share a number, and the mask.
            for (i = BP_TEV_REGISTER; i < BP_TEV_REGISTER + 8; i++) {
                send_bp_value(i, bp[i]);
            }
            if (bp_mask != 0xFFFFFF) {
                send_bp_value(BP_MASK, bp_mask);
            }
            p = pass(s, n);
            break;
        case OP_PS3_SCENE_END:
            n = 1;
            p = pass(s, n);
            break;
        case OP_PS3_WIPE:
            n = 5;
            p = pass(s, n);
            break;
        case OP_PS3_VEIL:
            n = 2;
            p = pass(s, n);
            break;
        case OP_PS3_GLOW:
            n = 26;
            p = pass(s, n);
            break;
        case OP_PS3_MEM_CHANGED:
            n = 9;
            p = pass(s, n);
            break;
        case OP_PS3_COPY:
            n = 17;
            p = pass(s, n);
            copy_open = 1;
            break;
        default:
            n = 1;
            p = pass(s, n);
            break;
        }
        if (p == NULL) {
            return;
        }
        s->pos += n;
    }
}

void fe_spu_main(uint32_t shared_ea)
{
    shared_at = shared_ea;
    read_shared();
    load_begin();
    run(&in);
}
