// Morphological antialiasing (Reshetov 2009) of a finished picture, by some SPUs together. tools/aabench has the same filter
// with its times.
//
// An edge is where two neighbours differ by more than the threshold in a colour channel. Along each line between two rows,
// a run of edge pixels ends where edges cross it. An end that turns to one side puts the real outline half a pixel to that
// side there, falling to none at the middle of the run; the area between gives how much of the other row each pixel takes.
// Columns are the same with the bits turned.
//
// Edges come first, for the whole picture, as bits. Then tiles of 64x64: from the bits, how much each pixel takes of its four
// neighbours; only a tile where that is anything is read, and only its changed rows are written.
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "jpeg_shared.h"
#include "smooth_shared.h"

typedef vec_uchar16 V;

enum {
    TILE = SMOOTH_TILE, WIDTH = SMOOTH_WIDTH, BLOCK = SMOOTH_BLOCK, COLUMN_BYTES = SMOOTH_COLUMN_BYTES,
    SHORT = 4,                    // runs up to this are done without a loop
    CHUNK = 4,                    // rows read at once for edges
    LONGEST = 128,                // a longer run is taken as one this long at each end
    SPAN = WIDTH / 2 + 4,         // columns of bits for half a row of tiles, from 2 before the first
    IN = TILE / 4 + 2             // vectors of a row of a tile with a neighbour at each side
};

// Decodes the video's next picture, if one waits (jpegspu.c); memory: JPEG_MEMORY bytes for it alone.
int jpeg_spu_step(uint32_t shared_ea, uint8_t* memory);

// The two stages use the same memory, and the video's decoder between two pictures.
static union {
    struct {
        V pixels[2][CHUNK * WIDTH / 4];
        V rows[TILE][2][16];
        V columns[2][COLUMN_BYTES / 16];
        V planes[3][WIDTH / 16];
    } e;
    struct {
        V zero;
        V rows[TILE + 2][2][16];
        uint64_t columns[5][2][SPAN];
        V in[TILE + 2][IN];
        V out[2][TILE][TILE / 4];
        V down[TILE + 1][4], up[TILE + 1][4], right[TILE + 1][4], left[TILE + 1][4], turned[2][TILE][4];
    } t;
} m __attribute__((aligned(128)));
_Static_assert(sizeof(m) >= JPEG_MEMORY, "the video's decoder does not fit");
static mfc_list_element_t get_list[TILE + 2] __attribute__((aligned(16)));
static uint64_t put_list[2][TILE] __attribute__((aligned(16)));
static uint8_t table[LONGEST + 1][LONGEST / 2] __attribute__((aligned(16)));
static uint8_t mirror[LONGEST + 1][LONGEST / 2] __attribute__((aligned(16)));
static uint32_t atom[32] __attribute__((aligned(128)));
static SmoothShared sh __attribute__((aligned(128)));
static uint32_t shared_at, picture;
// Of the picture: its lines, and its tiles down.
static uint32_t pitch, down;

static void wait(uint32_t tags)
{
    mfc_write_tag_mask(tags);
    mfc_read_tag_status_all();
}

static void get(void* ls, uint32_t ea, int size, int tag)
{
    int at;

    for (at = 0; at < size; at += 16384) {
        mfc_get((uint8_t*) ls + at, ea + at, size - at < 16384 ? size - at : 16384, tag, 0, 0);
    }
}

static void put(void* ls, uint32_t ea, int size, int tag)
{
    int at;

    for (at = 0; at < size; at += 16384) {
        mfc_put((uint8_t*) ls + at, ea + at, size - at < 16384 ? size - at : 16384, tag, 0, 0);
    }
}

enum { AT_ATOMIC = 256, AT_DONE = 384, AT_WORKER = 512, NEXT_EDGES = 1, DONE_EDGES, NEXT_TILES, DONE_TILES, NONE = 0x10000 };
_Static_assert(__builtin_offsetof(SmoothShared, picture) == AT_ATOMIC && __builtin_offsetof(SmoothShared, done) == AT_DONE &&
               __builtin_offsetof(SmoothShared, worker) == AT_WORKER, "layout");

// Adds to a counter of the picture; its value before. NONE when the others are past this picture. The first to come begins it.
static uint32_t take(int i)
{
    uint32_t v;

    do {
        mfc_getllar(atom, shared_at + AT_ATOMIC, 0, 0);
        mfc_read_atomic_status();
        spu_dsync();
        if (atom[0] != picture) {
            if ((int32_t) (atom[0] - picture) > 0) {
                return NONE;
            }
            atom[0] = picture;
            atom[NEXT_EDGES] = atom[DONE_EDGES] = atom[NEXT_TILES] = atom[DONE_TILES] = 0;
        }
        v = atom[i];
        atom[i] = v + 1;
        spu_dsync();
        mfc_putllc(atom, shared_at + AT_ATOMIC, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
    return v;
}

static void until(int i, uint32_t value)
{
    do {
        mfc_getllar(atom, shared_at + AT_ATOMIC, 0, 0);
        mfc_read_atomic_status();
        spu_dsync();
    } while (*(volatile uint32_t*) &atom[0] == picture && *(volatile uint32_t*) &atom[i] < value);
}

// table[n]: the weights of the first half of a run of n pixels whose end turns, in 256ths.
static void make_table(void)
{
    int n, i;

    for (n = 1; n <= LONGEST; n++) {
        const float half = n * 0.5f;

        for (i = 0; i < LONGEST / 2; i++) {
            const float a = i, b = i + 1 < half ? i + 1 : half;
            const float area = b > a ? (b - a) * 0.5f * (1.0f - (a + b) * 0.5f / half) : 0.0f;

            table[n][i] = (uint8_t) (area * 256.0f + 0.5f);
            mirror[n][LONGEST / 2 - 1 - i] = table[n][i];
        }
    }
}

// --- edges ---

static inline V differ(V r, V g, V b, V r1, V g1, V b1, V threshold)
{
    return spu_or(spu_or(spu_cmpgt(spu_absd(r, r1), threshold), spu_cmpgt(spu_absd(g, g1), threshold)),
                  spu_cmpgt(spu_absd(b, b1), threshold));
}

// A row's bits, against the one before it (kept in planes) and against the pixel before; the first pixel in the top bit.
static void row_edges(const V* p, V* above, V* before, V threshold)
{
    const V red_green = { 1, 5, 9, 13, 17, 21, 25, 29, 2, 6, 10, 14, 18, 22, 26, 30 };
    const V blue = { 3, 7, 11, 15, 19, 23, 27, 31, 3, 7, 11, 15, 19, 23, 27, 31 };
    const V firsts = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
    const V seconds = { 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31 };
    const V shifted = { 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30 };
    const V more = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 18, 19 };
    V *pr = m.e.planes[0], *pg = m.e.planes[1], *pb = m.e.planes[2];
    V lr = spu_splats(spu_extract(p[0], 1)), lg = spu_splats(spu_extract(p[0], 2)), lb = spu_splats(spu_extract(p[0], 3));
    const int groups = (int) sh.width / 128;
    int i, k;

    for (i = 0; i < groups; i++) {
        V a = spu_splats((uint8_t) 0), b = a;

        // Four groups of 16 pixels at a time, so that they overlap in the pipeline.
        for (k = 0; k < 2; k++, p += 16, pr += 4, pg += 4, pb += 4) {
#define LOAD(n)                                                                                                                  \
    const V q##n = spu_shuffle(p[n * 4], p[n * 4 + 1], red_green), s##n = spu_shuffle(p[n * 4 + 2], p[n * 4 + 3], red_green);   \
    const V r##n = spu_shuffle(q##n, s##n, firsts), g##n = spu_shuffle(q##n, s##n, seconds);                                     \
    const V b##n = spu_shuffle(spu_shuffle(p[n * 4], p[n * 4 + 1], blue), spu_shuffle(p[n * 4 + 2], p[n * 4 + 3], blue), firsts); \
    const vec_uint4 h##n = spu_gather(differ(r##n, g##n, b##n, pr[n], pg[n], pb[n], threshold));
#define BEFORE(n, red, green, blues) \
    const vec_uint4 v##n = spu_gather(differ(r##n, g##n, b##n, spu_shuffle(red, r##n, shifted), spu_shuffle(green, g##n, shifted),     \
                                             spu_shuffle(blues, b##n, shifted), threshold));
#define KEEP(n) pr[n] = r##n, pg[n] = g##n, pb[n] = b##n, a = spu_shuffle(a, (V) h##n, more), b = spu_shuffle(b, (V) v##n, more)
            LOAD(0) LOAD(1) LOAD(2) LOAD(3)
            BEFORE(0, lr, lg, lb) BEFORE(1, r0, g0, b0) BEFORE(2, r1, g1, b1) BEFORE(3, r2, g2, b2)
            KEEP(0);
            KEEP(1);
            KEEP(2);
            KEEP(3);
            lr = r3, lg = g3, lb = b3;
        }
        above[i] = a;
        before[i] = b;
    }
    // Behind the last pixel, up to the next row's bits, is no edge.
    for (; i < 16; i++) {
        above[i] = before[i] = spu_splats((uint8_t) 0);
    }
}

// 16x16 bytes, rows step vectors apart; to columns one after another.
static inline void turn_bytes(const V* from, int step, V* to, int to_step)
{
    const V high = { 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23 };
    const V low = { 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31 };
    V a[16], b[16];
    int i;

#pragma GCC unroll 8
    for (i = 0; i < 8; i++) {
        a[2 * i] = spu_shuffle(from[i * step], from[(i + 8) * step], high);
        a[2 * i + 1] = spu_shuffle(from[i * step], from[(i + 8) * step], low);
    }
#pragma GCC unroll 8
    for (i = 0; i < 8; i++) {
        b[2 * i] = spu_shuffle(a[i], a[i + 8], high);
        b[2 * i + 1] = spu_shuffle(a[i], a[i + 8], low);
    }
#pragma GCC unroll 8
    for (i = 0; i < 8; i++) {
        a[2 * i] = spu_shuffle(b[i], b[i + 8], high);
        a[2 * i + 1] = spu_shuffle(b[i], b[i + 8], low);
    }
#pragma GCC unroll 8
    for (i = 0; i < 8; i++) {
        to[2 * i * to_step] = spu_shuffle(a[i], a[i + 8], high);
        to[(2 * i + 1) * to_step] = spu_shuffle(a[i], a[i + 8], low);
    }
}

// 128 columns of the 64 rows' bits, to 8 bytes for each column.
static void turn_bits(const V* rows, V* to)
{
    const V halves = { 2, 3, 18, 19, 2, 3, 18, 19, 2, 3, 18, 19, 2, 3, 18, 19 };
    const V words = { 0, 1, 2, 3, 16, 17, 18, 19, 0, 1, 2, 3, 16, 17, 18, 19 };
    const V doubles = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
    V part[4][16], any = spu_splats((uint8_t) 0);
    int g, b, i;

    for (i = 0; i < TILE; i += 4) {
        any = spu_or(spu_or(any, spu_or(rows[i * 32], rows[(i + 1) * 32])), spu_or(rows[(i + 2) * 32], rows[(i + 3) * 32]));
    }
    if (spu_extract(spu_orx((vec_uint4) any), 0) == 0) {
        for (i = 0; i < 64; i++) {
            to[i] = any;
        }
        return;
    }
    for (g = 0; g < 4; g++) {
        turn_bytes(rows + g * 16 * 32, 32, part[g], 1);
    }
    for (b = 0; b < 16; b++) {
        const vec_ushort8 p0 = (vec_ushort8) part[0][b], p1 = (vec_ushort8) part[1][b];
        const vec_ushort8 p2 = (vec_ushort8) part[2][b], p3 = (vec_ushort8) part[3][b];

#define COLUMN(k)                                                                                                                \
    spu_shuffle(spu_shuffle((V) spu_gather((V) spu_rlmask(p0, (k) - 7)), (V) spu_gather((V) spu_rlmask(p1, (k) - 7)), halves),   \
                spu_shuffle((V) spu_gather((V) spu_rlmask(p2, (k) - 7)), (V) spu_gather((V) spu_rlmask(p3, (k) - 7)), halves), words)
        *to++ = spu_shuffle(COLUMN(0), COLUMN(1), doubles);
        *to++ = spu_shuffle(COLUMN(2), COLUMN(3), doubles);
        *to++ = spu_shuffle(COLUMN(4), COLUMN(5), doubles);
        *to++ = spu_shuffle(COLUMN(6), COLUMN(7), doubles);
    }
}

// Ones from a bit of the vector on.
static V behind(int bit)
{
    return (V) spu_rlmaskqw(spu_rlmaskqwbyte(spu_splats(0xFFFFFFFFu), -(bit >> 3)), -(bit & 7));
}

static void edges(int t, V threshold)
{
    const V none = spu_splats((uint8_t) 0);
    const int left = (int) sh.height - t * TILE, rows = left < TILE ? left : TILE, line = (int) sh.width / 4;
    const uint32_t from = sh.from + t * TILE * pitch;
    int c, r, i, d;

    get(m.e.pixels[0], from, CHUNK * pitch, 0);
    if (t > 0) {
        get(m.e.pixels[1], from - pitch, pitch, 1);
        wait(1 << 1);
        row_edges(m.e.pixels[1], m.e.rows[0][0], m.e.rows[0][1], threshold);
    }
    for (c = 0; c < rows / CHUNK; c++) {
        if ((c + 1) * CHUNK < rows) {
            get(m.e.pixels[~c & 1], from + (c + 1) * CHUNK * pitch, CHUNK * pitch, ~c & 1);
        }
        wait(1 << (c & 1));
        for (r = 0; r < CHUNK; r++) {
            row_edges(m.e.pixels[c & 1] + r * line, m.e.rows[c * CHUNK + r][0], m.e.rows[c * CHUNK + r][1], threshold);
        }
    }
    if (t == 0) {
        for (i = 0; i < 16; i++) {
            m.e.rows[0][0][i] = none;
        }
    }
    for (r = rows; r < TILE; r++) {
        for (i = 0; i < 16; i++) {
            m.e.rows[r][0][i] = m.e.rows[r][1][i] = none;
        }
    }
    // Nor are there edges behind the picture's own width: what is there is of no picture.
    for (i = (int) sh.shown / 128; i < (int) sh.width / 128; i++) {
        const int bits = (int) sh.shown - i * 128;
        const V in = bits > 0 ? spu_nand(behind(bits), behind(bits)) : none;

        for (r = 0; r < rows; r++) {
            m.e.rows[r][0][i] = spu_and(m.e.rows[r][0][i], in);
            m.e.rows[r][1][i] = spu_and(m.e.rows[r][1][i], in);
        }
    }
    put(m.e.rows, sh.rows + t * BLOCK, BLOCK, 2);
    for (d = 0; d < 2; d++) {
        for (i = 0; i < 32; i++) {
            m.e.columns[d][i] = m.e.columns[d][32 + sh.width / 2 + i] = none;
        }
        for (i = 0; i < (int) sh.width / 128; i++) {
            turn_bits(&m.e.rows[0][d][i], &m.e.columns[d][32 + i * 64]);
        }
    }
    put(m.e.columns, sh.columns + t * BLOCK, BLOCK, 2);
    wait(1 << 2);
}

// --- tiles ---

static inline int bit(const uint32_t* bits, int x)
{
    return bits[x >> 5] >> (31 - (x & 31)) & 1;
}

static inline int leading(uint32_t v)
{
    return (int) spu_extract(spu_cntlz(spu_promote(v, 0)), 0);
}

// Adds n bytes, whole vectors, at any address.
static inline void add(uint8_t* to, const uint8_t* from, int n)
{
    static const V count = { 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
    const V none = spu_splats((uint8_t) 0);
    V* p = (V*) ((uintptr_t) to & ~15u);
    // No byte of count is below 16, so nothing is borrowed.
    const V order = (V) spu_sub((vec_uint4) count, (vec_uint4) spu_splats((uint8_t) ((uintptr_t) to & 15)));
    V rest = none;

    for (; n > 0; n -= 16, from += 16, p++) {
        const V v = *(const V*) from;

        // The sums stay below 256.
        *p = (V) spu_add((vec_uint4) *p, (vec_uint4) spu_shuffle(rest, v, order));
        rest = v;
    }
    *p = (V) spu_add((vec_uint4) *p, (vec_uint4) spu_shuffle(rest, none, order));
}

static inline uint32_t word_of(V v)
{
    return spu_extract(spu_orx((vec_uint4) v), 0);
}

// The first zero bit from i on, and the first pixel of the run of ones that i is in.
static inline int run_end(const uint32_t* bits, int i)
{
    int w = i >> 5;
    uint32_t v = ~bits[w] & (0xFFFFFFFFu >> (i & 31));

    while (v == 0) {
        v = ~bits[++w];
    }
    return w * 32 + leading(v);
}

static inline int run_start(const uint32_t* bits, int i)
{
    int w = i >> 5;
    uint32_t v = ~bits[w] & ~(0xFFFFFFFFu >> (i & 31));

    while (v == 0) {
        v = ~bits[--w];
    }
    return w * 32 + leading(v & -v) + 1;
}

// Adds the half of a run from from to end that turns at from, or at end.
static inline void add_half(V sum[2][TILE * 3 / 16 + 1], const uint32_t* above, int x, int from, int end, int at_end)
{
    const int n = end - from > LONGEST ? LONGEST : end - from, size = ((n + 1) / 2 + 15) & ~15;
    uint8_t* to = (uint8_t*) sum[!bit(above, at_end ? end : from)] - x + TILE;

    if (at_end) {
        add(to + end - size, mirror[n] + LONGEST / 2 - size, size);
    } else {
        add(to + from, table[n], size);
    }
}

// The runs of more than SHORT pixels, for line: starts and ends have a bit for the first and the last pixel of those that turn
// there. At most one run each comes from before x and goes on behind the 64 pixels; the weights reach that far.
static __attribute__((noinline)) int long_runs(const uint32_t* across, const uint32_t* above, const uint32_t* below, int x, V starts, V ends,
                                              V* down, V* up)
{
    // Half a run may begin up to 64 pixels before, or end as many behind.
    V sum[2][TILE * 3 / 16 + 1];
    const V none = spu_splats((uint8_t) 0);
    const int stop = x + TILE;
    int i, from, end, any = 0;

    for (i = 0; i < TILE * 3 / 16 + 1; i++) {
        sum[0][i] = sum[1][i] = none;
    }
    for (i = 0; i < 2; i++) {
        uint32_t v = i ? spu_extract((vec_uint4) starts, 2) : spu_extract((vec_uint4) starts, 1);

        for (; v != 0; v &= ~(0x80000000u >> (from & 31))) {
            from = x + i * 32 + leading(v);
            add_half(sum, above, x, from, run_end(across, from), 0);
            any = 1;
        }
        v = i ? spu_extract((vec_uint4) ends, 2) : spu_extract((vec_uint4) ends, 1);
        for (; v != 0; v &= ~(0x80000000u >> ((end - 1) & 31))) {
            end = x + i * 32 + leading(v) + 1;
            add_half(sum, above, x, run_start(across, end - 1), end, 1);
            any = 1;
        }
    }
    if (bit(across, x - 1) & bit(across, x)) {
        from = run_start(across, x - 1);
        end = run_end(across, x);
        if (end - from > SHORT && from >= x - TILE && bit(above, from) != bit(below, from)) {
            add_half(sum, above, x, from, end, 0);
            any = 1;
        }
    }
    if (bit(across, stop - 1) & bit(across, stop)) {
        from = run_start(across, stop - 1);
        end = run_end(across, stop);
        if (end - from > SHORT && end < stop + TILE && bit(above, end) != bit(below, end)) {
            add_half(sum, above, x, from, end, 1);
            any = 1;
        }
    }
    if (any) {
        for (i = 0; i < 4; i++) {
            down[i] = (V) spu_add((vec_ushort8) down[i], (vec_ushort8) sum[0][4 + i]);
            up[i] = (V) spu_add((vec_ushort8) up[i], (vec_ushort8) sum[1][4 + i]);
        }
    }
    return any;
}

// A line's bits from 32 before the 64 pixels to 32 behind them; the pixels after, or before, each.
#define NEXT(v, k) ((V) spu_slqw((vec_uint4) (v), (k)))
#define PREVIOUS(v, k) ((V) spu_rlmaskqw((vec_uint4) (v), -(k)))
#define AND(a, b) spu_and(a, b)
#define OR(a, b) spu_or(a, b)

static const V middle = { 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0 };

// One of the weights of short runs for each of the 64 pixels, by three bits.
static inline __attribute__((always_inline)) uint32_t spread(V one, V two, V four, V* to)
{
    static const V weights = { 0, 11, 22, 85, 32, 64, 96, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    const uint32_t any = word_of(AND(OR(OR(one, two), four), middle));

#define SPREAD(k)                                                                                                                \
    to[k] = spu_shuffle(weights, weights, OR(OR(AND((V) spu_maskb(spu_extract((vec_ushort8) one, 2 + (k))), spu_splats((uint8_t) 1)),     \
                                                AND((V) spu_maskb(spu_extract((vec_ushort8) two, 2 + (k))), spu_splats((uint8_t) 2))),    \
                                             AND((V) spu_maskb(spu_extract((vec_ushort8) four, 2 + (k))), spu_splats((uint8_t) 4))))
    SPREAD(0);
    SPREAD(1);
    SPREAD(2);
    SPREAD(3);
    return any;
}

// The line between two rows, for 64 pixels: down gets the upper row's weights, up the lower one's; whether there are any. a
// has the edges along the line, u and b those that cross it above and below it. Runs of up to SHORT pixels, four of five, are
// done here, all at once: whatever the line has, it takes the same time. With more, starts and ends are for long_runs. Nothing is
// stored here, so that two calls overlap in the pipeline.
typedef struct Line {
    V down[4], up[4], starts, ends;
    uint32_t any, more;
} Line;

static inline __attribute__((always_inline)) Line line(V a, V u, V b)
{
    static const V sides = { 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0 };
    const V n1 = NEXT(a, 1), n2 = NEXT(a, 2), n3 = NEXT(a, 3), n4 = NEXT(a, 4), p1 = PREVIOUS(a, 1);
    // The first pixels of runs of 1, 2, 3, 4 and more.
    const V s1 = spu_andc(a, p1), s2 = AND(s1, n1), s3 = AND(s2, n2), s4 = AND(s3, n3);
    const V r1 = spu_andc(s1, n1), r2 = spu_andc(s2, n2), r3 = spu_andc(s3, n3), r4 = spu_andc(s4, n4), r5 = AND(s4, n4);
    const V last = AND(AND(spu_andc(a, n1), p1), AND(AND(PREVIOUS(a, 2), PREVIOUS(a, 3)), PREVIOUS(a, 4)));
    const V turns = spu_xor(u, b);
    Line l;

// Which pixels take what: a run of 1 gives 32 for each end that turns to this side; of 2, 64 to the pixel at that end; of 3, 85 and
// 11 to the middle one; of 4, 96 and 32. (x: at the first pixel, y: at the end, both with the place of the first.)
#define SIDE(d, to)                                                                                                              \
    {                                                                                                                            \
        const V x1 = AND(r1, d), y1 = AND(r1, NEXT(d, 1)), x2 = AND(r2, d), y2 = AND(r2, NEXT(d, 2));                            \
        const V x3 = AND(r3, d), y3 = AND(r3, NEXT(d, 3)), x4 = AND(r4, d), y4 = AND(r4, NEXT(d, 4));                            \
        const V back2 = PREVIOUS(y3, 2), back3 = PREVIOUS(y4, 3);                                                                \
        const V one = OR(OR(OR(x3, x2), AND(x1, y1)), OR(PREVIOUS(OR(spu_xor(x3, y3), y2), 1), back2));                          \
        const V two = OR(OR(x3, x4), OR(OR(PREVIOUS(AND(x3, y3), 1), back2), back3));                                            \
        const V four = OR(OR(OR(x1, y1), OR(x2, x4)), OR(OR(PREVIOUS(OR(y2, x4), 1), PREVIOUS(y4, 2)), back3));                  \
                                                                                                                                 \
        l.any |= spread(one, two, four, to);                                                                                     \
    }
    l.any = 0;
    {
        const V d = spu_andc(u, b);

        SIDE(d, l.down)
    }
    {
        const V d = spu_andc(b, u);

        SIDE(d, l.up)
    }
    l.starts = AND(AND(r5, turns), middle);
    l.ends = AND(AND(last, NEXT(turns, 1)), middle);
    l.more = word_of(OR(OR(l.starts, l.ends), AND(AND(a, n1), sides)));
    return l;
}

static inline void keep(const Line* l, V* down, V* up)
{
    down[0] = l->down[0], down[1] = l->down[1], down[2] = l->down[2], down[3] = l->down[3];
    up[0] = l->up[0], up[1] = l->up[1], up[2] = l->up[2], up[3] = l->up[3];
}

static inline void clear(V* p)
{
    p[0] = p[1] = p[2] = p[3] = spu_splats((uint8_t) 0);
}

// 16 bytes at any address.
static inline V load(const uint8_t* at)
{
    static const V order = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    const V* p = (const V*) ((uintptr_t) at & ~15u);

    return spu_shuffle(p[0], p[1], (V) spu_add((vec_uint4) order, (vec_uint4) spu_splats((uint8_t) ((uintptr_t) at & 15))));
}

// The vectors of four pixels to blend: where they are, where the result goes, their weights from the first of each array, and
// their place in a vector of weights. A list of them, so that several overlap in the pipeline.
enum { LIST = 80 };
static vec_uint4 todo[LIST];

static inline __attribute__((always_inline)) V blend_four(vec_uint4 item)
{
    const V before = { 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27 };
    const V behind = { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 };
    // A pixel's weight, for both halves of its word.
    static const V orders[4] = { { 16, 0, 16, 0, 16, 1, 16, 1, 16, 2, 16, 2, 16, 3, 16, 3 }, { 16, 4, 16, 4, 16, 5, 16, 5, 16, 6, 16, 6, 16, 7, 16, 7 },
                                 { 16, 8, 16, 8, 16, 9, 16, 9, 16, 10, 16, 10, 16, 11, 16, 11 },
                                 { 16, 12, 16, 12, 16, 13, 16, 13, 16, 14, 16, 14, 16, 15, 16, 15 } };
    const V join = { 0, 2, 0, 18, 0, 6, 0, 22, 0, 10, 0, 26, 0, 14, 0, 30 }, green = { 0, 1, 18, 3, 4, 5, 22, 7, 8, 9, 26, 11, 12, 13, 30, 15 };
    const V none = spu_splats((uint8_t) 0), alpha = (V) spu_splats(0xFF000000u);
    const vec_ushort8 low = spu_splats((uint16_t) 0xFF);
    const V *p = (const V*) spu_extract(item, 0), c = p[0];
    const uint32_t at = spu_extract(item, 2);
    const V order = *(const V*) ((const uint8_t*) orders + spu_extract(item, 3));
    vec_int4 red, blue, greens;

#define PART(k, pixels, weight)                                                                                                      const V q##k = pixels;                                                                                                           const vec_short8 w##k = weight;                                                                                                  const vec_short8 rb##k = (vec_short8) spu_and((vec_ushort8) q##k, low), g##k = (vec_short8) spu_rlmask((vec_ushort8) q##k, -8)
#define WEIGHT(array) (vec_short8) spu_shuffle(*(const V*) ((const uint8_t*) (array) + at), none, order)
    PART(0, p[IN], WEIGHT(m.t.down));
    PART(1, p[-IN], WEIGHT(m.t.up));
    PART(2, spu_shuffle(c, p[1], behind), WEIGHT(m.t.turned[0]));
    PART(3, spu_shuffle(p[-1], c, before), WEIGHT(m.t.turned[1]));
    PART(4, c, spu_sub(spu_splats((int16_t) 256), spu_add(spu_add(w0, w1), spu_add(w2, w3))));
#define SUM(multiply, n)     spu_add(spu_add(spu_add(multiply(w0, n##0), multiply(w1, n##1)), spu_add(multiply(w2, n##2), multiply(w3, n##3))),             spu_add(multiply(w4, n##4), spu_splats(128)))
    red = SUM(spu_mule, rb);
    blue = SUM(spu_mulo, rb);
    greens = SUM(spu_mulo, g);
    return spu_sel(spu_shuffle(spu_shuffle((V) red, (V) blue, join), (V) greens, green), c, alpha);
}

// The first n of the list, four at a time: n is a multiple of it.
static void blend(int n)
{
    int i;

    for (i = 0; i < n; i += 4) {
        const V a = blend_four(todo[i]), b = blend_four(todo[i + 1]), c = blend_four(todo[i + 2]), d = blend_four(todo[i + 3]);

        *(V*) spu_extract(todo[i], 1) = a;
        *(V*) spu_extract(todo[i + 1], 1) = b;
        *(V*) spu_extract(todo[i + 2], 1) = c;
        *(V*) spu_extract(todo[i + 3], 1) = d;
    }
}

// Together the neighbours give at most a whole pixel: halves the weights of a row where they are more.
static __attribute__((noinline)) void halve(V* d, V* u, V* r, V* l)
{
    const V halved = spu_splats((uint8_t) 0x7F);
    int k;

    for (k = 0; k < 4; k++) {
        const V much = spu_cmpgt(spu_avg(spu_avg(d[k], u[k]), spu_avg(r[k], l[k])), 62);

#define HALVE(v) v = spu_sel(v, spu_and((V) spu_rlmask((vec_ushort8) v, -1), halved), much)
        HALVE(d[k]);
        HALVE(u[k]);
        HALVE(r[k]);
        HALVE(l[k]);
    }
}

// The tile's pixels and those around it.
static void read_tile(int t, int x)
{
    const uint32_t from = sh.from + (t * TILE - 1) * pitch + (x - 4) * 4;
    // Two elements, as mfc_list_element_t has them.
    const vec_uint4 step = { 0, 2 * pitch, 0, 2 * pitch };
    vec_uint4 v = { IN * 16, from, IN * 16, from + pitch };
    int i;

    for (i = 0; i < TILE / 2 + 1; i++) {
        ((vec_uint4*) get_list)[i] = v;
        v = spu_add(v, step);
    }
    mfc_getl(m.t.in, 0, get_list, sizeof(get_list), 0, 0, 0);
}

// A column's bits for line, 32 of the rows of tiles before and behind and the 64 of this one. kind: 1 along the columns' line.
static inline V column(int kind, int j)
{
    static const V first[2] = { { 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23, 0, 0, 0, 0 },
                                { 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31, 0, 0, 0, 0 } };
    static const V second[2] = { { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 16, 17, 18, 19 },
                                 { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 24, 25, 26, 27 } };
    const int at = j & ~1;

    return spu_shuffle(spu_shuffle(*(const V*) &m.t.columns[1][kind][at], *(const V*) &m.t.columns[2][kind][at], first[j & 1]),
                       *(const V*) &m.t.columns[3][kind][at], second[j & 1]);
}

static __attribute__((noinline)) uint32_t long_column(int j, const Line* l, V* down, V* up)
{
    // The bits of this row of tiles from 192 on, two rows of tiles before and behind it, and zeros around.
    uint64_t w[3][7] __attribute__((aligned(16)));
    int i;

    for (i = 0; i < 5; i++) {
        w[0][i + 1] = m.t.columns[i][1][j];
        w[1][i + 1] = m.t.columns[i][0][j - 1];
        w[2][i + 1] = m.t.columns[i][0][j];
    }
    w[0][0] = w[0][6] = w[1][0] = w[1][6] = w[2][0] = w[2][6] = 0;
    return long_runs((const uint32_t*) w[0], (const uint32_t*) w[1], (const uint32_t*) w[2], 192, l->starts, l->ends, down, up);
}

static void tiles(int unit)
{
    const V none = spu_splats((uint8_t) 0);
    const int t = unit >> 1, half = (int) sh.width / 2, x0 = (unit & 1) * half;
    int i, k, r, c, n, at = 0, listed;
    uint32_t to;

    m.t.zero = none;
    get(m.t.rows, sh.rows + t * BLOCK - SMOOTH_ROW_BYTES, sizeof(m.t.rows), 0);
    for (i = 0; i < 5; i++) {
        for (k = 0; k < 2; k++) {
            get(m.t.columns[i][k], sh.columns + (t + i - 2) * BLOCK + k * COLUMN_BYTES + (TILE + x0 - 2) * 8,
                (half + 4) * 8, 0);
        }
    }
    wait(1 << 0);
    for (n = 0; n < half / TILE; n++) {
        const int x = x0 + n * TILE;
        uint32_t group[4] = { 0, 0, 0, 0 };
        uint64_t some = 0;
        uint32_t in_rows = 0, in_columns = 0;
        V above, spare[4];

        for (r = 0; r <= TILE; r++) {
            some |= *(const uint64_t*) ((const uint8_t*) m.t.rows[r + 1][0] + x / 8);
        }
        if (some != 0) {
            const uint8_t* row = (const uint8_t*) m.t.rows[0][1] + x / 8 - 4;

            above = load(row);

            // Two lines at a time; the last one has none beside it.
            for (r = 0; r <= TILE; r += 2, row += 2 * SMOOTH_ROW_BYTES) {
                const V along = load(row + SMOOTH_ROW_BYTES / 2), below = load(row + SMOOTH_ROW_BYTES);
                const V along2 = r < TILE ? load(row + SMOOTH_ROW_BYTES * 3 / 2) : none, below2 = r < TILE ? load(row + SMOOTH_ROW_BYTES * 2) : none;
                V *d = r > 0 ? m.t.down[r - 1] : m.t.down[TILE], *u = m.t.up[r];
                V *d2 = r < TILE ? m.t.down[r] : m.t.down[TILE], *u2 = r < TILE ? m.t.up[r + 1] : spare;

                if (word_of(AND(OR(along, along2), middle)) != 0) {
                    const Line one = line(along, above, below), two = line(along2, below, below2);

                    keep(&one, d, u);
                    keep(&two, d2, u2);
                    in_rows |= one.any | two.any;
                    if (__builtin_expect((one.more | two.more) != 0, 0)) {
                        const uint8_t(*rows)[2][SMOOTH_ROW_BYTES / 2] = (const uint8_t(*)[2][SMOOTH_ROW_BYTES / 2]) m.t.rows[r];

                        if (one.more) {
                            in_rows |= long_runs((const uint32_t*) rows[1][0], (const uint32_t*) rows[0][1], (const uint32_t*) rows[1][1], x,
                                                 one.starts, one.ends, d, u);
                        }
                        if (two.more) {
                            in_rows |= long_runs((const uint32_t*) rows[2][0], (const uint32_t*) rows[1][1], (const uint32_t*) rows[2][1], x,
                                                 two.starts, two.ends, d2, u2);
                        }
                    }
                } else {
                    clear(d);
                    clear(u);
                    clear(d2);
                    clear(u2);
                }
                above = below2;
            }
        }
        // While the pixels come, the columns.
        if (in_rows) {
            read_tile(t, x);
        }
        above = column(0, n * TILE + 1);
        for (c = 0; c <= TILE; c += 2) {
            const int j = n * TILE + 2 + c;
            const V along = column(1, j), below = column(0, j);
            const V along2 = c < TILE ? column(1, j + 1) : none, below2 = column(0, j + 1);
            V *d = c > 0 ? m.t.right[c - 1] : m.t.right[TILE], *u = m.t.left[c];
            V *d2 = c < TILE ? m.t.right[c] : m.t.right[TILE], *u2 = c < TILE ? m.t.left[c + 1] : spare;

            if (word_of(AND(OR(along, along2), middle)) != 0) {
                const Line one = line(along, above, below), two = line(along2, below, below2);
                uint32_t some = one.any | two.any;

                keep(&one, d, u);
                keep(&two, d2, u2);
                if (__builtin_expect((one.more | two.more) != 0, 0)) {
                    if (one.more) {
                        some |= long_column(j, &one, d, u);
                    }
                    if (two.more) {
                        some |= long_column(j + 1, &two, d2, u2);
                    }
                }
                // The first line also has the column before.
                in_columns |= some;
                group[c > 0 ? (c - 1) >> 4 : 0] |= some;
                group[c < TILE ? c >> 4 : 3] |= some;
            } else {
                clear(d);
                clear(u);
                clear(d2);
                clear(u2);
            }
            above = below2;
        }
        if (!in_rows && !in_columns) {
            continue;
        }
        if (!in_rows) {
            read_tile(t, x);
        }
        if (!in_rows) {
            for (r = 0; r < TILE; r++) {
                for (i = 0; i < 4; i++) {
                    m.t.down[r][i] = m.t.up[r][i] = none;
                }
            }
        }
        for (k = 0; k < 4; k++) {
            for (i = 0; i < 4; i++) {
                if (group[k]) {
                    turn_bytes(&m.t.right[k * 16][i], 4, &m.t.turned[0][i * 16][k], 4);
                    turn_bytes(&m.t.left[k * 16][i], 4, &m.t.turned[1][i * 16][k], 4);
                } else {
                    for (r = 0; r < 16; r++) {
                        m.t.turned[0][i * 16 + r][k] = m.t.turned[1][i * 16 + r][k] = none;
                    }
                }
            }
        }
        wait(1 << 0 | 1 << (at + 1));
        to = sh.to[picture % 4] + t * TILE * sh.to_pitch + x * 4;
        for (r = 0, k = 0, listed = 0; r < TILE; r++) {
            V *d = m.t.down[r], *u = m.t.up[r], *o = m.t.turned[0][r], *l = m.t.turned[1][r];
            const V a0 = OR(OR(d[0], u[0]), OR(o[0], l[0])), a1 = OR(OR(d[1], u[1]), OR(o[1], l[1]));
            const V a2 = OR(OR(d[2], u[2]), OR(o[2], l[2])), a3 = OR(OR(d[3], u[3]), OR(o[3], l[3]));

            if (word_of(OR(OR(a0, a1), OR(a2, a3))) != 0) {
                static const vec_uint4 fours[4] = { { 0, 0, 0, 0 }, { 16, 16, 0, 16 }, { 32, 32, 0, 32 }, { 48, 48, 0, 48 } };
                const vec_uint4 next = { 64, 64, 16, 0 };
                vec_uint4 item = { (uint32_t) &m.t.in[r + 1][1], (uint32_t) m.t.out[at][k], r * 64, 0 };
                V much = none;

                for (i = 0; i < TILE / 4; i += 4) {
                    m.t.out[at][k][i] = m.t.in[r + 1][1 + i], m.t.out[at][k][i + 1] = m.t.in[r + 1][2 + i];
                    m.t.out[at][k][i + 2] = m.t.in[r + 1][3 + i], m.t.out[at][k][i + 3] = m.t.in[r + 1][4 + i];
                }
                // Each goes into the list, and stays if it has a weight.
#define LISTED(n, a)                                                                                                             \
    {                                                                                                                            \
        const vec_uint4 full = spu_cmpeq((vec_uint4) (a), 0);                                                                    \
                                                                                                                                 \
        todo[listed] = item;                                                                                                     \
        listed += 1 + spu_extract((vec_int4) full, 0);                                                                           \
        todo[listed] = spu_add(item, fours[1]);                                                                                  \
        listed += 1 + spu_extract((vec_int4) full, 1);                                                                           \
        todo[listed] = spu_add(item, fours[2]);                                                                                  \
        listed += 1 + spu_extract((vec_int4) full, 2);                                                                           \
        todo[listed] = spu_add(item, fours[3]);                                                                                  \
        listed += 1 + spu_extract((vec_int4) full, 3);                                                                           \
        item = spu_add(item, next);                                                                                              \
        much = OR(much, spu_cmpgt(spu_avg(spu_avg(d[n], u[n]), spu_avg(o[n], l[n])), 62));                                       \
    }
                LISTED(0, a0)
                LISTED(1, a1)
                LISTED(2, a2)
                LISTED(3, a3)
                if (__builtin_expect(word_of(much) != 0, 0)) {
                    halve(d, u, o, l);
                }
                if (listed > LIST - TILE / 4 - 1) {
                    const int done = listed & ~3;

                    blend(done);
                    todo[0] = todo[done], todo[1] = todo[done + 1], todo[2] = todo[done + 2];
                    listed -= done;
                }
                // As a whole: an mfc_list_element_t's fields would each be read and written.
                put_list[at][k] = (uint64_t) (TILE * 4) << 32 | (to + r * sh.to_pitch);
                k++;
            }
        }
        if (listed > 0) {
            // The rest, the last one again where it is not a multiple.
            for (i = listed; i & 3; i++) {
                todo[i] = todo[listed - 1];
            }
            blend(i);
        }
        if (k > 0) {
            mfc_putl(m.t.out[at], 0, put_list[at], k * sizeof(put_list[0][0]), at + 1, 0, 0);
            at ^= 1;
        }
    }
    wait(1 << 1 | 1 << 2);
}

static void smooth(int worker, uint32_t start)
{
    const V threshold = spu_splats((uint8_t) sh.threshold);
    uint32_t u;

    pitch = sh.width * 4;
    down = (sh.height + TILE - 1) / TILE;
    while ((u = take(NEXT_EDGES)) < down) {
        edges(u, threshold);
        take(DONE_EDGES);
    }
    until(DONE_EDGES, down);
    while ((u = take(NEXT_TILES)) < down * 2) {
        // Edges left as they are are better than a picture that is late.
        if (start - spu_read_decrementer() < sh.limit) {
            tiles(u);
        } else {
            sh.worker[worker].left++;
        }
        if (take(DONE_TILES) == down * 2 - 1) {
            const uint32_t ticks = start - spu_read_decrementer();
            uint32_t label[4] __attribute__((aligned(16)));

            get(&sh.done, shared_at + AT_DONE, 128, 3);
            wait(1 << 3);
            sh.done = picture;
            sh.ticks += ticks;
            sh.most = sh.most > ticks ? sh.most : ticks;
            put(&sh.done, shared_at + AT_DONE, 128, 3);
            wait(1 << 3);
            label[(sh.label & 15) / 4] = picture;
            mfc_put(&label[(sh.label & 15) / 4], sh.label, 4, 3, 0, 0);
            wait(1 << 3);
        }
    }
}

static void put_load(uint32_t worker)
{
    load_end(&sh.worker[worker].load);
    put(&sh.worker[worker], shared_at + AT_WORKER + worker * 128, 128, 3);
    wait(1 << 3);
}

// arg: the SmoothShared; the worker's number in the upper half.
int main(uint64_t arg)
{
    const uint32_t worker = (uint32_t) (arg >> 32);
    uint32_t start;

    spu_write_decrementer(0xFFFFFFFF);
    shared_at = (uint32_t) arg;
    get(&sh, shared_at, sizeof(sh), 3);
    wait(1 << 3);
    picture = sh.done;
    make_table();
    for (;;) {
        get(&sh, shared_at, 256, 3);
        wait(1 << 3);
        if (worker >= sh.workers) {
            break;
        }
        start = spu_read_decrementer();
        if (sh.asked == picture) {
            // The last of the workers has the video too: it needs a few ms of some pictures, before a race.
            if (sh.jpeg != 0 && worker == sh.workers - 1) {
                load_begin();
                if (jpeg_spu_step(sh.jpeg, (uint8_t*) &m)) {
                    put_load(worker);
                }
                load_clock.on = 0;
            }
            while (start - spu_read_decrementer() < 20 * 80) { // 20 us
            }
            continue;
        }
        // What the RSX's thread wrote for it is older than the number.
        picture = sh.asked;
        load_begin();
        get(&sh.from, shared_at + 128, 128, 3);
        wait(1 << 3);
        smooth((int) worker, start);
        put_load(worker);
    }
    spu_thread_exit(0);
    return 0;
}
