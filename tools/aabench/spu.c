// Morphological antialiasing (Reshetov 2009) on an SPU, to learn what it costs at 1920x1080.
//
// An edge is where two neighbours differ by more than the threshold in a colour channel. Along each line between two rows,
// a run of edge pixels ends where edges cross it. An end that turns to one side puts the real outline half a pixel to that
// side there, falling to none at the middle of the run; the area between gives how much of the other row each pixel takes.
// Columns are done as rows of the turned picture. A thread takes strips of the picture in turn with the others.
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include "mlaa.h"

typedef vec_uchar16 V;

enum {
    ROWS = 16,                    // of a strip along rows
    COLUMNS = 32, SIDE = 4,       // of a strip along columns, and what is read on each side of it
    TURNED = 1088,                // the length of a column, a multiple of 32
    LONGEST = 128                 // a longer run is taken as one this long at each end
};

static V store[(ROWS + 2) * WIDTH / 4 > (COLUMNS + 2 * SIDE) * TURNED / 4 ? (ROWS + 2) * WIDTH / 4
                                                                          : (COLUMNS + 2 * SIDE) * TURNED / 4] __attribute__((aligned(128)));
// Columns come and go in slices of 16 rows, some on their way while others are turned.
enum { SLICES = 4, WIDE = (COLUMNS + 2 * SIDE) / 4 };
static V slice[SLICES][16 * WIDE] __attribute__((aligned(128)));
static mfc_list_element_t list[SLICES][16] __attribute__((aligned(16)));
static V last_row[WIDTH / 4];
// The blend weights of a row, in 256ths, towards the row above and the one below, from vector ROOM on: what a run adds may
// begin before the row and end behind it.
enum { ROOM = LONGEST / 2 / 16, WEIGHTS = WIDTH / 16 + 2 * ROOM + 1 };
static V weights[3][WEIGHTS];
static uint32_t across[WIDTH / 32 + 1], turns[2][WIDTH / 32 + 2];
static uint8_t table[LONGEST + 1][LONGEST / 2] __attribute__((aligned(16)));
static uint8_t mirror[LONGEST + 1][LONGEST / 2] __attribute__((aligned(16)));
static Job job;
static uint32_t runs, waited;

static void wait(uint32_t tags)
{
    const uint32_t from = spu_read_decrementer();

    mfc_write_tag_mask(tags);
    mfc_read_tag_status_all();
    waited += from - spu_read_decrementer();
}

// table[n]: the weights of the first half of a run of n pixels whose end turns.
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

// A bit for each pixel that differs from the one of the other row, the first pixel in the top bit.
static inline void edges(const V* a, const V* b, uint32_t* bits, int words, V threshold)
{
    const vec_uint4 rgb = spu_splats(0x00FFFFFFu), none = spu_splats(0u);
    int w, i;

    for (w = 0; w < words; w++, a += 8, b += 8) {
        vec_uint4 r[8], x;

        for (i = 0; i < 8; i++) {
            r[i] = spu_gather(spu_cmpeq(spu_and((vec_uint4) spu_cmpgt(spu_absd(a[i], b[i]), threshold), rgb), none));
        }
        x = spu_or(spu_or(spu_or(spu_sl(r[0], 28), spu_sl(r[1], 24)), spu_or(spu_sl(r[2], 20), spu_sl(r[3], 16))),
                   spu_or(spu_or(spu_sl(r[4], 12), spu_sl(r[5], 8)), spu_or(spu_sl(r[6], 4), r[7])));
        bits[w] = ~spu_extract(x, 0);
    }
}

// The same for each pixel and the one before it.
static inline void turns_of(const V* a, uint32_t* bits, int words, V threshold)
{
    const vec_uint4 rgb = spu_splats(0x00FFFFFFu), none = spu_splats(0u);
    const V before = { 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27 };
    V last = spu_shuffle(a[0], a[0], ((V) { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 }));
    int w, i;

    for (w = 0; w < words; w++, a += 8) {
        vec_uint4 r[8], x;

        for (i = 0; i < 8; i++) {
            const V p = spu_shuffle(last, a[i], before);

            r[i] = spu_gather(spu_cmpeq(spu_and((vec_uint4) spu_cmpgt(spu_absd(a[i], p), threshold), rgb), none));
            last = a[i];
        }
        x = spu_or(spu_or(spu_or(spu_sl(r[0], 28), spu_sl(r[1], 24)), spu_or(spu_sl(r[2], 20), spu_sl(r[3], 16))),
                   spu_or(spu_or(spu_sl(r[4], 12), spu_sl(r[5], 8)), spu_or(spu_sl(r[6], 4), r[7])));
        bits[w] = ~spu_extract(x, 0);
    }
    bits[words] = 0;
}

static inline int bit(const uint32_t* bits, int x)
{
    return bits[x >> 5] >> (31 - (x & 31)) & 1;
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

// The runs of the line between two rows: down gets the upper row's weights, up the lower one's.
static void line(const uint32_t* above, const uint32_t* below, uint8_t* down, uint8_t* up, int length)
{
    int x = 0;

    for (;;) {
        int w = x >> 5, from, n, end, size;
        uint32_t v = across[w] << (x & 31) >> (x & 31);

        while (v == 0) {
            if (++w >= length >> 5) {
                return;
            }
            v = across[w];
        }
        from = w * 32 + (int) spu_extract(spu_cntlz(spu_promote(v, 0)), 0);
        v = ~across[w] & (0xFFFFFFFFu >> (from & 31));
        while (v == 0) {
            v = ++w < length >> 5 ? ~across[w] : 0x80000000u;
        }
        x = w * 32 + (int) spu_extract(spu_cntlz(spu_promote(v, 0)), 0);
        runs++;
        n = x - from > LONGEST ? LONGEST : x - from;
        size = ((n + 1) / 2 + 15) & ~15;
        end = bit(above, from) - bit(below, from);
        if (end != 0) {
            add((end > 0 ? down : up) + from, table[n], size);
        }
        end = bit(above, x) - bit(below, x);
        if (end != 0) {
            add((end > 0 ? down : up) + x - size, mirror[n] + LONGEST / 2 - size, size);
        }
        if (x >= length) {
            return;
        }
    }
}

// The low halves of a product.
static inline vec_short8 times(vec_short8 a, vec_short8 b)
{
    const V low = { 2, 3, 18, 19, 6, 7, 22, 23, 10, 11, 26, 27, 14, 15, 30, 31 };

    return (vec_short8) spu_shuffle((V) spu_mule(a, b), (V) spu_mulo(a, b), low);
}

static inline vec_ushort8 mixed(V c, V u, V d, V wu, V wd, V half, V weight)
{
    const V none = spu_splats((uint8_t) 0);
    const vec_short8 c16 = (vec_short8) spu_shuffle(c, none, half);
    const vec_short8 a = times(spu_sub((vec_short8) spu_shuffle(u, none, half), c16), (vec_short8) spu_shuffle(wu, none, weight));
    const vec_short8 b = times(spu_sub((vec_short8) spu_shuffle(d, none, half), c16), (vec_short8) spu_shuffle(wd, none, weight));

    // Between 0 and 255 * 256 in the end, whatever overflows on the way.
    return (vec_ushort8) spu_add(spu_add(spu_sl(c16, 8), spu_splats((int16_t) 128)), spu_add(a, b));
}

static inline V blend(V c, V u, V d, V wu, V wd, V first)
{
    const V high = { 16, 0, 16, 1, 16, 2, 16, 3, 16, 4, 16, 5, 16, 6, 16, 7 };
    const V low = { 16, 8, 16, 9, 16, 10, 16, 11, 16, 12, 16, 13, 16, 14, 16, 15 };
    const V tops = { 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30 };

    return spu_shuffle((V) mixed(c, u, d, wu, wd, high, first),
                       (V) mixed(c, u, d, wu, wd, low, (V) spu_add((vec_ushort8) first, spu_splats((uint16_t) 2))), tops);
}

// Row c in place, between u and d as they were.
static void blend_row(V* c, const V* u, const V* d, const V* up, const V* down, int length)
{
    // Both pixels of a half vector: a weight for each of the eight channels, 16 for the high byte.
    const V first = { 16, 0, 16, 0, 16, 0, 16, 0, 16, 1, 16, 1, 16, 1, 16, 1 };
    int i, k;

    for (i = 0; i < length / 16; i++, c += 4, u += 4, d += 4) {
        const V wu = up[i], wd = down[i];
        V order = first;

        if (spu_extract(spu_orx((vec_uint4) spu_or(wu, wd)), 0) == 0) {
            continue;
        }
        for (k = 0; k < 4; k++) {
            c[k] = blend(c[k], u[k], d[k], wu, wd, order);
            // The next four pixels: 4 more in the odd bytes.
            order = (V) spu_add((vec_ushort8) order, spu_splats((uint16_t) 4));
        }
    }
}

static inline void copy(V* to, const V* from, int n)
{
    int i;

    for (i = 0; i < n; i += 4) {
        const V a = from[i], b = from[i + 1], c = from[i + 2], d = from[i + 3];

        to[i] = a;
        to[i + 1] = b;
        to[i + 2] = c;
        to[i + 3] = d;
    }
}

static inline void clear(V* to)
{
    int i;

    for (i = 0; i < WEIGHTS; i++) {
        to[i] = spu_splats((uint8_t) 0);
    }
}

// Rows 1 to n of the strip, of length pixels, between rows 0 and n + 1.
static void filter(V* rows, int n, int length, V threshold)
{
    const int stride = length / 4;
    V *up = weights[0], *down = weights[1], *next = weights[2], *t;
    int r;

    clear(up);
    turns_of(rows, turns[0], length / 32, threshold);
    for (r = 0; r <= n; r++) {
        V *row = rows + r * stride;

        clear(down);
        clear(next);
        turns_of(row + stride, turns[(r + 1) & 1], length / 32, threshold);
        edges(row, row + stride, across, length / 32, threshold);
        line(turns[r & 1], turns[(r + 1) & 1], (uint8_t*) (down + ROOM), (uint8_t*) (next + ROOM), length);
        if (r > 0) {
            static V now[WIDTH / 4];

            copy(now, row, stride);
            blend_row(row, last_row, row + stride, up + ROOM, down + ROOM, length);
            copy(last_row, now, stride);
        } else {
            copy(last_row, row, stride);
        }
        t = up;
        up = next;
        next = t;
    }
}

static void rows_strip(int y, V threshold)
{
    enum { SIZE = 16384 };
    const int n = HEIGHT - y < ROWS ? HEIGHT - y : ROWS;
    const int first = y > 0 ? y - 1 : 0, last = y + n < HEIGHT ? y + n : HEIGHT - 1;
    uint8_t* to = (uint8_t*) (store + (first - (y - 1)) * (WIDTH / 4));
    int at, left = (last - first + 1) * PITCH;

    for (at = 0; at < left; at += SIZE) {
        mfc_get(to + at, job.from + first * PITCH + at, left - at < SIZE ? left - at : SIZE, 1, 0, 0);
    }
    wait(1 << 1);
    if (y == 0) {
        copy(store, store + WIDTH / 4, WIDTH / 4);
    }
    if (y + n == HEIGHT) {
        copy(store + (n + 1) * (WIDTH / 4), store + n * (WIDTH / 4), WIDTH / 4);
    }
    filter(store, n, WIDTH, threshold);
    left = n * PITCH;
    for (at = 0; at < left; at += SIZE) {
        mfc_put((uint8_t*) store + PITCH + at, job.to + y * PITCH + at, left - at < SIZE ? left - at : SIZE, 1, 0, 0);
    }
    wait(1 << 1);
}

static inline void turn(const V* a, int from, V* to, int step)
{
    const V one = { 0, 1, 2, 3, 16, 17, 18, 19, 4, 5, 6, 7, 20, 21, 22, 23 };
    const V two = { 8, 9, 10, 11, 24, 25, 26, 27, 12, 13, 14, 15, 28, 29, 30, 31 };
    const V p = spu_shuffle(a[0], a[2 * from], one), q = spu_shuffle(a[from], a[3 * from], one);
    const V r = spu_shuffle(a[0], a[2 * from], two), s = spu_shuffle(a[from], a[3 * from], two);

    to[0] = spu_shuffle(p, q, one);
    to[step] = spu_shuffle(p, q, two);
    to[2 * step] = spu_shuffle(r, s, one);
    to[3 * step] = spu_shuffle(r, s, two);
}

// Slice k of the rows, of size bytes each from column x.
static void move(int k, int x, int size, uint32_t ea, int put)
{
    const int b = k % SLICES, y = k * 16, n = HEIGHT - y < 16 ? HEIGHT - y : 16;
    int i;

    for (i = 0; i < n; i++) {
        list[b][i].notify = 0;
        list[b][i].reserved = 0;
        list[b][i].size = size;
        list[b][i].eal = ea + (y + i) * PITCH + x * 4;
    }
    if (put) {
        mfc_putl(slice[b], 0, list[b], n * sizeof(list[b][0]), b + 1, 0, 0);
    } else {
        mfc_getl(slice[b], 0, list[b], n * sizeof(list[b][0]), b + 1, 0, 0);
    }
}

static void columns_strip(int x, V threshold)
{
    enum { ALL = (HEIGHT + 15) / 16, STEP = TURNED / 4 };
    int k, i, j;

    for (k = 0; k < SLICES; k++) {
        move(k, x - SIDE, WIDE * 16, job.from, 0);
    }
    for (k = 0; k < ALL; k++) {
        const V* a = slice[k % SLICES];

        wait(1 << (k % SLICES + 1));
        for (j = 0; j < 4; j++) {
            for (i = 0; i < WIDE; i++) {
                turn(a + j * 4 * WIDE + i, WIDE, store + i * 4 * STEP + k * 4 + j, STEP);
            }
        }
        if (k + SLICES < ALL) {
            move(k + SLICES, x - SIDE, WIDE * 16, job.from, 0);
        }
    }
    // Behind the last row, and beside the picture: the same pixels again, so no edge.
    for (i = 0; i < WIDE * 4; i++) {
        V* end = store + i * STEP + HEIGHT / 4;

        end[0] = end[1] = spu_shuffle(end[-1], end[-1], ((V) { 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15 }));
    }
    if (x == 0) {
        copy(store + (SIDE - 1) * STEP, store + SIDE * STEP, STEP);
    }
    if (x + COLUMNS == WIDTH) {
        copy(store + (SIDE + COLUMNS) * STEP, store + (SIDE + COLUMNS - 1) * STEP, STEP);
    }
    filter(store + (SIDE - 1) * STEP, COLUMNS, TURNED, threshold);
    for (k = 0; k < ALL; k++) {
        V* a = slice[k % SLICES];

        if (k >= SLICES) {
            wait(1 << (k % SLICES + 1));
        }
        for (j = 0; j < 4; j++) {
            for (i = 0; i < COLUMNS / 4; i++) {
                turn(store + (SIDE + i * 4) * STEP + k * 4 + j, STEP, a + j * 4 * (COLUMNS / 4) + i, COLUMNS / 4);
            }
        }
        move(k, x, COLUMNS * 4, job.to, 1);
    }
    wait(((1 << SLICES) - 1) << 1);
}

int main(uint64_t arg)
{
    uint32_t start, i, n;
    V threshold;

    spu_write_decrementer(0xFFFFFFFF);
    start = spu_read_decrementer();
    mfc_get(&job, (uint32_t) arg, sizeof(job), 1, 0, 0);
    wait(1 << 1);
    make_table();
    threshold = spu_splats((uint8_t) job.threshold);
    for (n = 0; n < job.repeats; n++) {
        runs = 0;
        for (i = job.index; i < (job.columns ? WIDTH / COLUMNS : (HEIGHT + ROWS - 1) / ROWS); i += job.count) {
            if (job.columns) {
                columns_strip(i * COLUMNS, threshold);
            } else {
                rows_strip(i * ROWS, threshold);
            }
        }
    }
    job.runs = runs;
    job.wait = waited;
    job.ticks = start - spu_read_decrementer();
    mfc_put(&job, (uint32_t) arg, sizeof(job), 1, 0, 0);
    wait(1 << 1);
    spu_thread_exit(0);
    return 0;
}
