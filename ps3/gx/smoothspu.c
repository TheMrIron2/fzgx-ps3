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

#include "smooth_shared.h"

typedef vec_uchar16 V;

enum {
    TILE = SMOOTH_TILE, WIDTH = SMOOTH_WIDTH, BLOCK = SMOOTH_BLOCK, COLUMN_BYTES = SMOOTH_COLUMN_BYTES,
    CHUNK = 8,                    // rows read at once for edges
    LONGEST = 128,                // a longer run is taken as one this long at each end
    SPAN = WIDTH / 2 + 4,         // columns of bits for half a row of tiles, from 2 before the first
    IN = TILE / 4 + 2             // vectors of a row of a tile with a neighbour at each side
};

// The two stages use the same memory.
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
static mfc_list_element_t get_list[TILE + 2] __attribute__((aligned(16))), put_list[2][TILE] __attribute__((aligned(16)));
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

// The line between two rows, for the 64 pixels from bit x on: down gets the upper row's weights, up the lower one's. A zero
// bit has to be somewhere before x and behind it. 0 when there is nothing.
static int line(const uint32_t* across, const uint32_t* above, const uint32_t* below, int x, V* down, V* up)
{
    // Half a run may begin up to 64 pixels before, or end as many behind.
    V sum[2][TILE * 3 / 16 + 1];
    const V none = spu_splats((uint8_t) 0);
    const int stop = x + TILE;
    int w = x >> 5, from, end, n, size, i, any = 0;
    uint32_t v = across[w];

    if ((v | across[w + 1]) == 0) {
        down[0] = down[1] = down[2] = down[3] = none;
        up[0] = up[1] = up[2] = up[3] = none;
        return 0;
    }
    for (i = 0; i < TILE * 3 / 16 + 1; i++) {
        sum[0][i] = sum[1][i] = none;
    }
    if (v >> 31) {
        do {
            v = ~across[--w];
        } while (v == 0);
        from = w * 32 + 32 - (31 - leading(v & -v));
    } else {
        while (v == 0) {
            v = across[++w];
        }
        from = w * 32 + leading(v);
    }
    for (;;) {
        w = from >> 5;
        v = ~across[w] & (0xFFFFFFFFu >> (from & 31));
        while (v == 0) {
            v = ~across[++w];
        }
        end = w * 32 + leading(v);
        n = end - from > LONGEST ? LONGEST : end - from;
        size = ((n + 1) / 2 + 15) & ~15;
        i = bit(above, from) - bit(below, from);
        if (i != 0 && from >= x - TILE) {
            add((uint8_t*) sum[i < 0] + from - x + TILE, table[n], size);
            any = 1;
        }
        i = bit(above, end) - bit(below, end);
        if (i != 0 && end < stop + TILE) {
            add((uint8_t*) sum[i < 0] + end - size - x + TILE, mirror[n] + LONGEST / 2 - size, size);
            any = 1;
        }
        if (end >= stop) {
            break;
        }
        w = end >> 5;
        v = across[w] & (0xFFFFFFFFu >> (end & 31));
        while (v == 0 && (w + 1) * 32 < stop) {
            v = across[++w];
        }
        if (v == 0) {
            break;
        }
        from = w * 32 + leading(v);
    }
    for (i = 0; i < 4; i++) {
        down[i] = sum[0][4 + i];
        up[i] = sum[1][4 + i];
    }
    return any;
}

// The low halves of a product.
static inline vec_short8 times(vec_short8 a, vec_short8 b)
{
    const V low = { 2, 3, 18, 19, 6, 7, 22, 23, 10, 11, 26, 27, 14, 15, 30, 31 };

    return (vec_short8) spu_shuffle((V) spu_mule(a, b), (V) spu_mulo(a, b), low);
}

// What the pixels c take of a and of b, by the weights wa and wb of the bytes that weight picks, added to sum. Whatever
// overflows on the way, the end is between 0 and 255 * 256.
static inline vec_short8 taken(vec_short8 sum, V c, V a, V b, V wa, V wb, V half, V weight)
{
    const V none = spu_splats((uint8_t) 0);
    const vec_short8 c16 = (vec_short8) spu_shuffle(c, none, half);

    sum = spu_add(sum, times(spu_sub((vec_short8) spu_shuffle(a, none, half), c16), (vec_short8) spu_shuffle(wa, none, weight)));
    return spu_add(sum, times(spu_sub((vec_short8) spu_shuffle(b, none, half), c16), (vec_short8) spu_shuffle(wb, none, weight)));
}

static inline uint32_t word_of(V v)
{
    return spu_extract(spu_orx((vec_uint4) v), 0);
}

// A row of the tile, blended. The weights have a byte for each pixel: 4 vectors for each neighbour.
static inline void blend(const V* in, V* out, const V* down, const V* up, const V* right, const V* left)
{
    const V high = { 16, 0, 16, 1, 16, 2, 16, 3, 16, 4, 16, 5, 16, 6, 16, 7 };
    const V low = { 16, 8, 16, 9, 16, 10, 16, 11, 16, 12, 16, 13, 16, 14, 16, 15 };
    const V tops = { 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30 };
    const V first = { 16, 0, 16, 0, 16, 0, 16, 0, 16, 1, 16, 1, 16, 1, 16, 1 };
    const V before = { 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27 };
    const V behind = { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 };
    const V none = spu_splats((uint8_t) 0);
    V w[4][4], much = none;
    uint32_t todo = 0;
    int k;

#pragma GCC unroll 4
    for (k = 0; k < 4; k++) {
        const V d = down[k], u = up[k], r = right[k], l = left[k];

        w[k][0] = d, w[k][1] = u, w[k][2] = r, w[k][3] = l;
        out[k * 4] = in[k * 4], out[k * 4 + 1] = in[k * 4 + 1], out[k * 4 + 2] = in[k * 4 + 2], out[k * 4 + 3] = in[k * 4 + 3];
        // A bit for each vector of four pixels with nothing to do.
        todo = todo << 4 | spu_extract(spu_gather(spu_cmpeq((vec_uint4) spu_or(spu_or(d, u), spu_or(r, l)), 0)), 0);
        much = spu_or(much, spu_cmpgt(spu_avg(spu_avg(d, u), spu_avg(r, l)), 62));
    }
    // Together at most a whole pixel.
    if (__builtin_expect(word_of(much) != 0, 0)) {
        const V halved = spu_splats((uint8_t) 0x7F);

        for (k = 0; k < 4; k++) {
            much = spu_cmpgt(spu_avg(spu_avg(down[k], up[k]), spu_avg(right[k], left[k])), 62);
#define HALVE(n) w[k][n] = spu_sel(w[k][n], spu_and((V) spu_rlmask((vec_ushort8) w[k][n], -1), halved), much)
            HALVE(0);
            HALVE(1);
            HALVE(2);
            HALVE(3);
        }
    }
    todo = ~todo & 0xFFFF;
    do {
        const int i = leading(todo) - 16;
        const V *p = in + i, *v = w[i >> 2];
        const V c = p[0], n = spu_shuffle(c, p[1], behind), b = spu_shuffle(p[-1], c, before);
        const V w0 = (V) spu_add((vec_ushort8) first, spu_splats((uint16_t) ((i & 3) * 4)));
        const V w1 = (V) spu_add((vec_ushort8) w0, spu_splats((uint16_t) 2));
        const vec_short8 half = spu_splats((int16_t) 128);
        vec_short8 s0 = spu_add(spu_sl((vec_short8) spu_shuffle(c, none, high), 8), half);
        vec_short8 s1 = spu_add(spu_sl((vec_short8) spu_shuffle(c, none, low), 8), half);

        todo &= ~(0x8000u >> i);
        s0 = taken(s0, c, p[IN], p[-IN], v[0], v[1], high, w0);
        s0 = taken(s0, c, n, b, v[2], v[3], high, w0);
        s1 = taken(s1, c, p[IN], p[-IN], v[0], v[1], low, w1);
        s1 = taken(s1, c, n, b, v[2], v[3], low, w1);
        out[i] = spu_shuffle((V) s0, (V) s1, tops);
    } while (todo != 0);
}

static void tiles(int unit)
{
    const V none = spu_splats((uint8_t) 0);
    const int t = unit >> 1, half = (int) sh.width / 2, x0 = (unit & 1) * half;
    int i, k, r, c, n, at = 0;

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
        const uint64_t(*bits)[SPAN] = m.t.columns[2];
        uint64_t group[4] = { 0, 0, 0, 0 };
        uint64_t some = 0;
        int in_rows = 0, in_columns = 0;

        for (r = 0; r <= TILE; r++) {
            some |= *(const uint64_t*) ((const uint8_t*) m.t.rows[r + 1][0] + x / 8);
        }
        if (some != 0) {
            for (r = 0; r <= TILE; r++) {
                in_rows |= line((const uint32_t*) m.t.rows[r + 1][0], (const uint32_t*) m.t.rows[r][1],
                                (const uint32_t*) m.t.rows[r + 1][1], x, r > 0 ? m.t.down[r - 1] : m.t.down[TILE], m.t.up[r]);
            }
        }
        for (c = 0; c <= TILE; c++) {
            const int j = n * TILE + 2 + c;

            if (bits[1][j] != 0) {
                // The bits of this row of tiles from 192 on, two rows of tiles before and behind it, and zeros around.
                uint64_t w[3][7] __attribute__((aligned(16)));

                for (i = 0; i < 5; i++) {
                    w[0][i + 1] = m.t.columns[i][1][j];
                    w[1][i + 1] = m.t.columns[i][0][j - 1];
                    w[2][i + 1] = m.t.columns[i][0][j];
                }
                w[0][0] = w[0][6] = w[1][0] = w[1][6] = w[2][0] = w[2][6] = 0;
                if (line((const uint32_t*) w[0], (const uint32_t*) w[1], (const uint32_t*) w[2], 192,
                         c > 0 ? m.t.right[c - 1] : m.t.right[TILE], m.t.left[c])) {
                    in_columns = 1;
                    group[c > 0 ? (c - 1) >> 4 : 0] = 1;
                    group[c < TILE ? c >> 4 : 3] = 1;
                }
            } else {
                V* p = c > 0 ? m.t.right[c - 1] : m.t.right[TILE];

                p[0] = p[1] = p[2] = p[3] = none;
                p = m.t.left[c];
                p[0] = p[1] = p[2] = p[3] = none;
            }
        }
        if (!in_rows && !in_columns) {
            continue;
        }
        for (i = 0; i < TILE + 2; i++) {
            get_list[i].notify = 0;
            get_list[i].reserved = 0;
            get_list[i].size = IN * 16;
            get_list[i].eal = sh.from + (t * TILE - 1 + i) * pitch + (x - 4) * 4;
        }
        mfc_getl(m.t.in, 0, get_list, sizeof(get_list), 0, 0, 0);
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
        for (r = 0, k = 0; r < TILE; r++) {
            const V *d = m.t.down[r], *u = m.t.up[r], *o = m.t.turned[0][r], *l = m.t.turned[1][r];
            V any = spu_or(spu_or(spu_or(d[0], d[1]), spu_or(d[2], d[3])), spu_or(spu_or(u[0], u[1]), spu_or(u[2], u[3])));

            any = spu_or(any, spu_or(spu_or(spu_or(o[0], o[1]), spu_or(o[2], o[3])), spu_or(spu_or(l[0], l[1]), spu_or(l[2], l[3]))));
            if (word_of(any) != 0) {
                blend(&m.t.in[r + 1][1], m.t.out[at][k], d, u, o, l);
                put_list[at][k].notify = 0;
                put_list[at][k].reserved = 0;
                put_list[at][k].size = TILE * 4;
                put_list[at][k].eal = sh.to[picture % 4] + (t * TILE + r) * sh.to_pitch + x * 4;
                k++;
            }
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
            while (start - spu_read_decrementer() < 20 * 80) { // 20 us
            }
            continue;
        }
        // What the RSX's thread wrote for it is older than the number.
        picture = sh.asked;
        get(&sh.from, shared_at + 128, 128, 3);
        wait(1 << 3);
        smooth((int) worker, start);
        sh.worker[worker].busy += start - spu_read_decrementer();
        put(&sh.worker[worker], shared_at + AT_WORKER + worker * 128, 128, 3);
        wait(1 << 3);
    }
    spu_thread_exit(0);
    return 0;
}
