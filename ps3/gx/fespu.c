// The command reader: the GX commands of the game's ring to the GP thread's ring, without the register writes that change
// nothing. More than half of them only repeat what the register holds. Between two draws only the last value of a
// register counts, so the writes wait here for the next draw and then go out in one piece. The output is a stream of the
// same commands. Runs on an SPU, or on a thread in the host builds.
#include <string.h>

#include "fe_shared.h"
#include "fe_sort.h"
#include "fe_facing.h"
#include "fe_unseen.h"
#include "gx_regs.h"
#include "vxspu_io.h"

// The SPU has only whole, aligned loads and stores of 16 bytes: a byte costs as much as all of them.
#ifdef __SPU__
#include <spu_intrinsics.h>

// The 8 bytes at p.
static inline uint64_t load8(const uint8_t* p)
{
    const qword* q = (const qword*) ((uintptr_t) p & ~(uintptr_t) 15);
    const int at = (int) ((uintptr_t) p & 15);

    return si_to_ullong(si_or(si_shlqby(q[0], si_from_int(at)), si_rotqmby(q[1], si_from_int(at - 16))));
}

// Writes the 8 bytes; those after them, up to the next multiple of 16, are lost.
static inline void store8(uint8_t* p, uint64_t v)
{
    qword* q = (qword*) ((uintptr_t) p & ~(uintptr_t) 15);
    const int at = (int) ((uintptr_t) p & 15);
    const qword bytes = si_from_ullong(v), right = si_from_int(-at);

    q[0] = si_selb(q[0], si_rotqmby(bytes, right), si_rotqmby(si_il(-1), right));
    if (at > 8) {
        q[1] = si_shlqby(bytes, si_from_int(16 - at));
    }
}

// Four words from anywhere to a multiple of 16 bytes.
static inline void copy16(uint32_t* to, const uint8_t* p)
{
    const qword* q = (const qword*) ((uintptr_t) p & ~(uintptr_t) 15);
    const int at = (int) ((uintptr_t) p & 15);

    *(qword*) to = si_or(si_shlqby(q[0], si_from_int(at)), si_rotqmby(q[1], si_from_int(at - 16)));
}

// Which of the four words differ, the first in bit 3. Both are aligned.
static inline uint32_t differ(const uint32_t* a, const uint32_t* b)
{
    return ~si_to_uint(si_gb(si_ceq(*(const qword*) a, *(const qword*) b))) & 15;
}

// For the parts of the work (FE_PART_*): counts down, but not while the reader waits.
static uint32_t idled;
static inline uint32_t part_now(void) { return spu_read_decrementer() + idled; }
#else
static inline uint64_t load8(const uint8_t* p)
{
    uint64_t v;

    memcpy(&v, p, 8);
    return v;
}

static inline void store8(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }
static inline void copy16(uint32_t* to, const uint8_t* p) { memcpy(to, p, 16); }

static inline uint32_t differ(const uint32_t* a, const uint32_t* b)
{
    return (a[0] != b[0]) << 3 | (a[1] != b[1]) << 2 | (a[2] != b[2]) << 1 | (a[3] != b[3]);
}

static uint32_t idled;
static inline uint32_t part_now(void) { return idled; }
#endif

#define LINE 128u
// A window on a stream or a display list. Every command but a draw's vertices fits.
#define WIN (16u << 10)
#define LIST_WIN (4u << 10)
#define OUT_WIN (4u << 10)
#define MAX_COMMAND (WIN / 2)
#define EMPTY_BYTES 512 // the most of a draw that gx_draw_is_empty looks at here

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

// Solid parts that wait for nearer ones, in the stream's order, each with the registers that it is drawn with.
#define HELD 10
static struct Held {
    uint32_t bp[BP_SLOTS], cp[256], xf[XF_WORDS] __attribute__((aligned(16)));
    FePart part;
    uint32_t alpha; // whether it writes the picture's alpha
    uint32_t ask;
    uint8_t command[9];
} held[HELD], stream;
static uint32_t held_n;
static FeDepths held_depths;
static uint32_t held_view[13]; // XF registers 0x1A to 0x26: all of them have the same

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
    const uint32_t from = part_now();

    load_end(&spu.load);
    vxio_wait_us(2);
    idled += from - part_now();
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
    // While parts are held, not all that is read is in the output.
    spu.in_tail = in.pos - (held_n != 0);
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

// The first n of the bytes of v, at most 8.
static inline void put8(uint64_t v, uint32_t n)
{
    const uint32_t at = out_pos - out_base;

    if (OUT_WIN - at <= 8) {
        put(&v, n);
        return;
    }
    store8(out_buf + at, v);
    out_pos += n;
}

// Registers.

static inline void set_bit(uint32_t* map, uint32_t i)
{
    map[i >> 5] |= 0x80000000u >> (i & 31);
}

// A hash of the registers as the GP thread has them: the sum of one number for each register's value, so that a write costs the same
// whatever the others hold. 0 for what does not say how a draw is set up (backend.c, draw_setup).
static uint64_t setup_sum;

static uint64_t setup_word(uint32_t i, uint32_t v)
{
    uint32_t a = (v ^ i * 0x9E3779B9u) * 0x85EBCA6Bu, b = (v + i * 0x27D4EB2Fu) * 0x165667B1u;

    a = (a ^ a >> 13) * 0xC2B2AE35u;
    b = (b ^ b >> 15) * 0xCC9E2D51u;
    return (uint64_t) (a ^ a >> 16) << 32 | (b ^ b >> 14);
}

// The register classes of gp.c (bp_class): TEV, raster state, textures. Without the sizes of lines and points and the indirect
// matrices: a draw that reads those has no use for the hash. And without the TEV's own colours (256 on), which the game fades and
// moves in every picture: the GP thread reads those.
static inline uint32_t setup_bp(uint32_t i)
{
    static const uint32_t counts[8] = { 0x8000FFFF, 0xC0FF0000, 0xF0000040, 0, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0x0003FFFC };

    return i < 256 && ((counts[i >> 5] << (i & 31)) >> 31) != 0;
}

// Of the CP: the vertex descriptor and formats. They choose the vertex program's inputs.
static inline uint32_t setup_cp(uint32_t i)
{
    return i - CP_VCD_LO < 0x50;
}

// Of the XF's registers all but the matrix indices and the width and height of the view, which a camera changes in every picture:
// gp.c's xf_gen, and the projection's depths, for the fog.
static inline uint32_t setup_xf(uint32_t i)
{
    return i >= XF_MEM_SIZE && i - (XF_MEM_SIZE + 0x18) >= 2 && i - (XF_MEM_SIZE + 0x20) >= 4;
}

static void setup_start(void)
{
    uint32_t i;

    setup_sum = 0;
    for (i = 0; i < BP_SLOTS; i++) {
        setup_sum += setup_bp(i) ? setup_word(i, bp_sent[i]) : 0;
    }
    for (i = 0; i < 256; i++) {
        setup_sum += setup_cp(i) ? setup_word(0x400 + i, cp_sent[i]) : 0;
    }
    for (i = XF_MEM_SIZE; i < XF_WORDS; i++) {
        setup_sum += setup_xf(i) ? setup_word(0x800 + i, xf_sent[i]) : 0;
    }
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
                put8((uint64_t) (OP_LOAD_CP << 8 | i) << 48 | (uint64_t) v << 16, 6);
                if (setup_cp(i)) {
                    setup_sum += setup_word(0x400 + i, v) - setup_word(0x400 + i, cp_sent[i]);
                }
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

    put8((uint64_t) OP_LOAD_XF << 56 | (uint64_t) count << 40 | (uint64_t) addr << 24, 5);
    put(&xf_want[first], 4 * n);
    if (first >= XF_MEM_SIZE) {
        uint32_t i;

        for (i = first; i < first + n; i++) {
            if (setup_xf(i) && xf_want[i] != xf_sent[i]) {
                setup_sum += setup_word(0x800 + i, xf_want[i]) - setup_word(0x800 + i, xf_sent[i]);
            }
        }
    }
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
            uint32_t b = __builtin_clz(bits), g = w * 32 + b, a = 4 * g, z = a + 4, words;

            bits &= ~(0x80000000u >> b);
            // Only the words that changed: a register beside them may cost the GP thread work.
            words = differ(&xf_want[a], &xf_sent[a]);
            if (words == 0) {
                continue;
            }
            a += (uint32_t) __builtin_clz(words) - 28;
            z -= (uint32_t) __builtin_ctz(words);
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
    put8((uint64_t) OP_LOAD_BP << 56 | (uint64_t) (reg << 24 | (v & 0xFFFFFF)) << 24, 5);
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
                if (setup_bp(i)) {
                    setup_sum += setup_word(i, bp_want[i]) - setup_word(i, bp_sent[i]);
                }
                bp_sent[i] = bp_want[i];
            }
        }
    }
}

// The GP thread then has every register as the stream has it.
static void send_registers(void)
{
    if (any_dirty) {
        const uint32_t from = part_now();

        any_dirty = 0;
        send_cp();
        send_xf();
        send_bp();
        spu.parts[FE_PART_SEND] += from - part_now();
    }
}

// Far parts last.

static inline void every_bit(uint32_t* map, uint32_t n)
{
    uint32_t i;

    for (i = 0; i < n / 32; i++) {
        map[i] = ~0u;
    }
    if (n % 32 != 0) {
        map[i] = ~0u << (32 - n % 32);
    }
}

static void keep_registers(struct Held* h)
{
    memcpy(h->bp, bp_want, sizeof(bp_want));
    memcpy(h->cp, cp_want, sizeof(cp_want));
    memcpy(h->xf, xf_want, sizeof(xf_want));
}

static void take_registers(const struct Held* h)
{
    memcpy(bp_want, h->bp, sizeof(bp_want));
    memcpy(cp_want, h->cp, sizeof(cp_want));
    memcpy(xf_want, h->xf, sizeof(xf_want));
    every_bit(bp_dirty, BP_SLOTS);
    every_bit(cp_dirty, 256);
    every_bit(xf_dirty, XF_GROUPS);
    any_dirty = 1;
}

// ask: the word for fe_tell, or 0.
static void put_list(const uint8_t* command, uint32_t ask)
{
    if (ask != 0) {
        uint8_t c[5] = { OP_PS3_ASK, ask >> 24, ask >> 16, ask >> 8, ask };

        put(c, 5);
    }
    {
        const uint64_t sum = setup_sum != 0 ? setup_sum : 1;

        put8((uint64_t) OP_PS3_SETUP << 56 | sum >> 8, 8);
        put8(sum << 56, 1);
    }
    put(command, 9);
}

// Draws those of the held parts whose bit is set, and any before them that may not come after them. The near ones first.
static void release(uint32_t out)
{
    uint32_t i, j, n = 0;

    if (out == 0) {
        return;
    }
    for (i = held_n; i-- != 0;) {
        for (j = i + 1; j < held_n && !((out >> i) & 1); j++) {
            if (((out >> j) & 1) && !fe_apart(&held_depths, &held[j].part, &held[i].part)) {
                out |= 1u << i;
            }
        }
    }
    keep_registers(&stream);
    while (out != 0) {
        uint32_t best = HELD;

        for (i = 0; i < held_n; i++) {
            if (!((out >> i) & 1) || (best != HELD && held[i].part.near >= held[best].part.near)) {
                continue;
            }
            for (j = 0; j < i; j++) {
                if (((out >> j) & 1) && !fe_apart(&held_depths, &held[i].part, &held[j].part)) {
                    break;
                }
            }
            best = j == i ? i : best;
        }
        take_registers(&held[best]);
        send_registers();
        put_list(held[best].command, held[best].ask);
        held[best].command[0] = 0;
        out &= ~(1u << best);
    }
    for (i = 0; i < held_n; i++) {
        if (held[i].command[0] != 0) {
            if (n != i) {
                held[n] = held[i];
            }
            n++;
        }
    }
    held_n = n;
    take_registers(&stream);
}

// What comes next must find all in the picture that the stream has before it. why: FE_WHY_*.
static inline void release_all(uint32_t why)
{
    if (held_n != 0) {
        spu.why[why]++;
        release((1u << held_n) - 1);
    }
}

// Whether a draw with these registers covers whatever is behind it, and nothing else: depths tested and written, and no blend.
// The game has the blend of clear things on for solid ones too, with an alpha of 1. Then it is SOLID_ASK: only the GP thread knows.
enum { SOLID_NO, SOLID_YES, SOLID_ASK };
static int solid(void)
{
    const uint32_t depth = bp_want[0x40], blend = bp_want[0x41], factors = (blend >> 5) & 0x3F;

    if ((depth & 0x11) != 0x11 || ((depth >> 1) & 7) != 3 || (blend & 0x802) || !(blend & 8) ||
        (bp_want[0xF5] & 0xC)) { // depths from a texture
        return SOLID_NO;
    }
    // One times the new color and none of the old one; its alpha, or one, and the rest of the old one.
    return !(blend & 1) || factors == 1 << 3 ? SOLID_YES : factors == (4 << 3 | 5) || factors == (1 << 3 | 5) ? SOLID_ASK : SOLID_NO;
}

static inline uint32_t mix(uint32_t h, uint32_t v)
{
    h = (h ^ v) * 2654435761u;
    return h ^ h >> 15;
}

// A word for a list and all the registers that its alpha depends on. Never 0.
static uint32_t solid_word(const uint8_t* command)
{
    static const uint8_t runs[][2] = { { 0x00, 1 }, { 0x28, 8 }, { 0x40, 4 }, { 0x80, 0x60 }, { 0xF3, 1 }, { 0xF6, 8 } };
    uint32_t h = mix(mix(2166136261u, be32(command + 1)), be32(command + 5)), i, j;

    for (i = 0; i < sizeof(runs) / sizeof(runs[0]); i++) {
        for (j = 0; j < runs[i][1]; j++) {
            h = mix(h, bp_want[runs[i][0] + j]);
        }
    }
    // The TEV's own colors: the even ones have the alpha, above the red.
    for (i = 0; i < 16; i += 2) {
        h = mix(h, bp_want[256 + i] >> 12);
    }
    for (i = 0x09; i <= 0x11; i++) {
        h = mix(h, i - 0x0A < 4 ? xf_want[XF_MEM_SIZE + i] & 0xFF : xf_want[XF_MEM_SIZE + i]);
    }
    return h != 0 ? h : 1;
}

static int known_solid(uint32_t word)
{
    static uint32_t line[4] __attribute__((aligned(128)));
    const uint32_t at = word >> (32 - FE_SOLID_BITS);

    vxio_get(line, ppu.solids_ea + 4 * (at & ~3u), 16);
    return line[at & 3] == word;
}

// A list of draws. Its own place in the output is now, or later when it is far. True when it is held.
static int hold(const uint8_t* command, const FeBox* b, uint32_t* ask)
{
    const uint32_t* view_now = &xf_want[XF_MEM_SIZE + 0x1A];
    const uint32_t alpha = (bp_want[0x41] >> 4) & 1;
    FePart r;
    int first = 1;
    uint32_t left, i, out = 0, least_at = 0;
    struct Held* h;

    int is;

    if (!ppu.sort || ppu.solids_ea == 0) {
        release_all(FE_WHY_OTHER);
        return 0;
    }
    is = solid();
    if (is == SOLID_ASK) {
        // Each time: what a texture holds may change.
        *ask = solid_word(command);
        is = known_solid(*ask);
    }
    if (!is) {
        release_all(FE_WHY_CLEAR);
        return 0;
    }
    if (b == NULL) {
        release_all(FE_WHY_BOX);
        return 0;
    }
    if (held_n != 0 && (memcmp(held_view, view_now, sizeof(held_view)) != 0 || held[0].alpha != alpha)) {
        release_all(FE_WHY_VIEW);
    }
    if (held_n == 0) {
        memcpy(held_view, view_now, sizeof(held_view));
        if (!fe_depths(&held_depths, &xf_want[XF_MEM_SIZE])) {
            return 0;
        }
    }
    for (left = b->matrices & FE_BOX_MATRICES; left != 0; left &= left - 1) {
        const uint32_t bit = 31 - __builtin_clz(left & -left);
        const uint32_t row = bit == 31 ? xf_want[XF_MEM_SIZE + 0x18] & 0x3F : 3 * bit;
        const float *half = b->half, longest = half[0] > half[1] ? half[0] : half[1];
        const float hollow = (float) ((b->matrices >> FE_BOX_HOLLOW_SHIFT) & FE_BOX_HOLLOW_MASK) * (1.0f / 1024.0f) *
                             (half[2] > longest ? half[2] : longest);
        FePart one;

        if (first) {
            fe_part(&r, b->center, half, hollow, &xf_want[4 * row]);
            first = 0;
        } else {
            fe_part(&one, b->center, half, hollow, &xf_want[4 * row]);
            fe_part_join(&r, &one);
        }
    }
    for (i = 0; i < held_n; i++) {
        if (!fe_apart(&held_depths, &r, &held[i].part)) {
            out |= 1u << i;
        }
    }
    // A small one saves less than its registers cost, and one around the eye has little nearer than it.
    if (r.wide < FE_SORT_WIDE || r.near < FE_SORT_FAR) {
        spu.why[FE_WHY_NEAR] += out != 0;
        release(out);
        return 0;
    }
    // It waits behind those that it may not pass.
    if (held_n == HELD) {
        for (i = 1; i < HELD; i++) {
            least_at = held[i].part.near < held[least_at].part.near ? i : least_at;
        }
        spu.why[FE_WHY_FULL]++;
        release(1u << least_at);
    }
    h = &held[held_n++];
    keep_registers(h);
    h->part = r;
    h->alpha = alpha;
    h->ask = *ask;
    memcpy(h->command, command, 9);
    spu.held++;
    return 1;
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
        release_all(FE_WHY_EFFECT);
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

    view_known &= first + n <= XF_MEM_SIZE + 0x1A || first > XF_MEM_SIZE + 0x26;
    if (((first | n) & 3) == 0) {
        for (g = 0; g < n; g += 4) {
            copy16(&xf_want[first + g], p + 4 * g);
        }
    } else {
        memcpy(&xf_want[first], p, 4 * n);
    }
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
        setup_start();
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
    uint32_t looks = 0, from;

    // What is read so far goes back to the game.
    read_shared();
    if ((ppu.turn & 1) == 0 || ppu.in_head == have) {
        // Nothing more: the GP thread gets all there is meanwhile. Held parts wait a little for the game's next ones.
        if (held_n == 0) {
            send_registers();
        }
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
            if (held_n != 0 && ++looks == FE_SORT_LOOKS) {
                release_all(FE_WHY_IDLE);
                send_registers();
                publish();
            }
            idle();
        }
        load_begin();
        waited = 1;
    }
    from = part_now();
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
    spu.parts[FE_PART_STREAM] += from - part_now();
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
typedef struct Pages {
    uint32_t number[LINE / 4 + 4] __attribute__((aligned(128)));
} Pages;

static void pages_start(Pages* p, uint32_t paddr, uint32_t size)
{
    const uint32_t first = paddr >> 12, n = ((paddr + size - 1) >> 12) - first + 1, skip = first & 3;

    if (n <= LINE / 4) {
        vxio_start(p->number, ppu.pages_ea + 4 * (first - skip), (4 * (skip + n) + 15) & ~15u);
    }
}

// After pages_start with the same place, and vxio_finish.
static int written_since(const Pages* p, uint32_t paddr, uint32_t size, uint32_t stamp)
{
    const uint32_t *page = p->number, first = paddr >> 12, n = ((paddr + size - 1) >> 12) - first + 1, skip = first & 3;
    uint32_t i;

    if (n > LINE / 4) {
        return 1;
    }
    for (i = skip; i < skip + n; i++) {
        if ((int32_t) (page[i] - stamp) > 0) {
            return 1;
        }
    }
    return 0;
}

static FeFacing facing_line[2] __attribute__((aligned(128)));

// The box of a list, as it says for the registers as they are; NULL: none. box_holds then has to say that it is whole and still right.
static const FeBox* find_box(uint32_t paddr, uint32_t size)
{
    static FeBox line[2] __attribute__((aligned(128)));
    const FeBox* b = line;
    uint32_t vat, array;

    if (ppu.boxes_ea == 0 || size == 0) {
        return NULL;
    }
    // The facings too, for away: a second trip would take as long as this one.
    vxio_start(line, ppu.boxes_ea + fe_box_slot(paddr, size) * LINE, LINE);
    if (ppu.facings_ea != 0) {
        vxio_start(facing_line, ppu.facings_ea + fe_box_slot(paddr, size) * (uint32_t) sizeof(facing_line), sizeof(facing_line));
    }
    vxio_finish();
    if (b->paddr != paddr || b->size != size) {
        b++;
        if (b->paddr != paddr || b->size != size) {
            return NULL;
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
        return NULL;
    }
    return b;
}

// The game says that it wrote before it writes the call.
static int box_holds(const FeBox* b)
{
    static Pages list, array;

    if ((b->matrices & FE_BOX_MATRICES) == 0 || b->check != fe_box_check(b)) {
        return 0;
    }
    pages_start(&list, b->paddr, b->size);
    if (b->base != 0) {
        pages_start(&array, b->read_at, b->read_size);
    }
    vxio_finish();
    return !written_since(&list, b->paddr, b->size, b->stamp) &&
           !(b->base != 0 && written_since(&array, b->read_at, b->read_size, b->stamp));
}

// Whether all that is in the box, which find_box gave, faces away.
static int away(const FeBox* b)
{
    const FeFacing* const line = facing_line;
    const uint32_t cull = (bp_want[0x00] >> 14) & 3, one = b->matrices & FE_BOX_MATRICES;
    const FeFacing* f = line;
    float center[4] __attribute__((aligned(16)));
    uint32_t row, second;

    // With more matrices the parts turn on their own.
    if (ppu.facings_ea == 0 || cull == 0 || cull == 3 || one == 0 || (one & (one - 1)) != 0) {
        return 0;
    }
    // Which of the line's two: the one that was made for this box.
    second = fe_facing_check(&line[1], b->check) == line[1].check;
    if (!second && fe_facing_check(&line[0], b->check) != line[0].check) {
        return 0;
    }
    f += second;
    row = one == FE_BOX_ANY_MATRIX ? xf_want[XF_MEM_SIZE + 0x18] & 0x3F : 3 * (31 - __builtin_clz(one));
    memcpy(center, b->center, sizeof(b->center));
    center[3] = 0.0f;
    return fe_away(f, center, &xf_want[4 * row], &xf_want[XF_MEM_SIZE], cull);
}

// Whether what is in the box has nothing in the picture.
static int unseen(const FeBox* b)
{
    float center[4] __attribute__((aligned(16))), half[4] __attribute__((aligned(16)));
    uint32_t left, out = ~0u;

    if (!view_known) {
        fe_view(&view, &xf_want[XF_MEM_SIZE], bp_want[BP_SCISSOR_0], bp_want[BP_SCISSOR_1]);
        view_known = 1;
    }
    memcpy(center, b->center, sizeof(b->center));
    memcpy(half, b->half, sizeof(b->half));
    center[3] = half[3] = 0.0f;
    for (left = b->matrices & FE_BOX_MATRICES; left != 0 && out != 0; left &= left - 1) {
        uint32_t bit = 31 - __builtin_clz(left & -left);
        uint32_t row = bit == 31 ? xf_want[XF_MEM_SIZE + 0x18] & 0x3F : 3 * bit;

        out &= fe_outside(&view, center, half, &xf_want[4 * row]);
    }
    return out != 0;
}

static void run(Src* s);

static void call_list(const uint8_t* command)
{
    uint32_t ea = translate(be32(command + 1)), size = be32(command + 5);
    const FeBox* b;
    int holds = 0, out, back, draws;
    uint32_t ask = 0, from, to;
    uint8_t c[9];

    memcpy(c, command, 9);
    if (ea == 0) {
        spu.bad++;
        return;
    }
    wait_copies();
    spu.lists++;
    from = part_now();
    b = find_box(be32(c + 1), size);
    out = b != NULL && ppu.unseen != FE_UNSEEN_DRAW && unseen(b);
    back = !out && b != NULL && ppu.unseen != FE_UNSEEN_DRAW && away(b);
    to = part_now();
    spu.parts[FE_PART_TEST] += from - to;
    holds = b != NULL && box_holds(b);
    from = part_now();
    spu.parts[FE_PART_HOLDS] += to - from;
    if ((out || back) && holds) {
        spu.unseen_lists++;
        spu.away_lists += back;
        if (ppu.unseen == FE_UNSEEN_DROP) {
            return;
        }
        release_all(FE_WHY_OTHER);
        send_registers();
        put("\x79", 1);
    }
    // Only lists of draws have a box (backend.c).
    draws = holds || only_draws(ea, size);
    spu.parts[FE_PART_LIST] += from - part_now();
    if (draws) {
        b = holds ? b : NULL;
        if (hold(c, b, &ask)) {
            return;
        }
        send_registers();
        put_list(c, ask);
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
    const uint32_t op = p[0], count = be16(p + 1), size = vertex_size(op & 7);
    uint32_t left = 3 + count * size;

    if (left == 3) {
        s->pos += 3;
        return 1;
    }
    if (s->list && s->limit - s->pos < left) {
        return 0;
    }
    // A longer one goes on, and the GP thread looks (gp.c).
    if (left <= EMPTY_BYTES && gx_draw_is_empty(op, count, size, peek(s, left) + 3)) {
        spu.empty_draws++;
        s->pos += left;
        return 1;
    }
    release_all(FE_WHY_STREAM);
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
        release_all(FE_WHY_OTHER);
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
        uint32_t op;

        // Most of the stream: registers, one after the other, as far as buf has them.
        for (n = s->pos; s->end - n >= 8; ) {
            const uint64_t w = load8(s->buf + (n - s->start));

            op = (uint32_t) (w >> 56);
            if (op == OP_LOAD_BP) {
                bp_write((uint32_t) (w >> 24));
                n += 5;
            } else if (op == OP_LOAD_CP) {
                cp_write((uint32_t) (w >> 48) & 0xFF, (uint32_t) (w >> 16));
                n += 6;
            } else if (op == OP_NOP) {
                n++;
            } else {
                break;
            }
        }
        if (n != s->pos) {
            s->pos = n;
            continue;
        }
        op = p[0];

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
            release_all(FE_WHY_OTHER);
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
