// The parts of a quad that a texture leaves clear. See cut.h.
#include "cut.h"

#include "rsxdev.h"

// Cells across a quad, or down: a texture that repeats three times.
#define LINES 48

bool cut_any(const u16 cells[CUT_CELLS])
{
    u32 c, all = 0xFFFF;

    for (c = 0; c < CUT_CELLS; c++) {
        all &= cells[c];
    }
    return all != 0xFFFF;
}

static u32 cell_at(int k, u32 wrap)
{
    if (wrap == DEV_WRAP_CLAMP) {
        return (u32) (k < 0 ? 0 : k > CUT_CELLS - 1 ? CUT_CELLS - 1 : k);
    }
    if (wrap == DEV_WRAP_MIRROR) {
        k &= 2 * CUT_CELLS - 1;
        return (u32) (k < CUT_CELLS ? k : 2 * CUT_CELLS - 1 - k);
    }
    return (u32) k & (CUT_CELLS - 1);
}

// The lines between cells that cross a side from texcoord c[0] to c[1], as fractions of it from 0 to 1, and the cell after
// each. The number of cells, or 0.
static int split(const float c[2], u32 wrap, float at[LINES + 1], u8 cell[LINES])
{
    const float a = c[0] * CUT_CELLS, b = c[1] * CUT_CELLS, lo = a < b ? a : b, hi = a < b ? b : a;
    int first, last, n, i;

    if (!(lo > -4096.0f && hi < 4096.0f)) {
        return 0;
    }
    first = (int) lo - (lo < (float) (int) lo);
    last = (int) hi - (hi <= (float) (int) hi);
    last = last < first ? first : last;
    n = last - first + 1;
    if (n > LINES) {
        return 0;
    }
    at[0] = 0.0f;
    for (i = 0; i < n; i++) {
        const int k = a <= b ? first + i : last - i;

        cell[i] = (u8) cell_at(k, wrap);
        at[i + 1] = i == n - 1 ? 1.0f : ((float) (a <= b ? k + 1 : k) - a) / (b - a);
    }
    return n;
}

// Rows of cells drawn as one: those from y0 to y1, where any of them has something.
typedef struct Band {
    u64 mask;
    int y0, y1, runs;
    float area; // of the quad
} Band;

// Counts a band's runs of cells and its area, and fills the gaps that cost less than two sides of a rectangle.
static void band_measure(Band* b, const float xs[LINES + 1], const float ys[LINES + 1], int nx, float pixels)
{
    const float height = ys[b->y1] - ys[b->y0];
    float width = 0.0f;
    int x, gap = -1;

    b->runs = 0;
    for (x = 0; x < nx; x++) {
        if (!((b->mask >> x) & 1)) {
            continue;
        }
        if (x == 0 || !((b->mask >> (x - 1)) & 1)) {
            if (gap >= 0 && (xs[x] - xs[gap]) * height * pixels < 4.0f * CUT_VERTEX) {
                b->mask |= ((1ull << x) - 1) & ~((1ull << gap) - 1);
                width += xs[x] - xs[gap];
            } else {
                b->runs++;
            }
        }
        width += xs[x + 1] - xs[x];
        gap = x + 1;
    }
    b->area = width * height;
}

int cut_quad(const u16 cells[CUT_CELLS], const u8 wrap[2], const float s[2], const float t[2], float pixels, CutRect out[CUT_RECTS],
             float* share)
{
    float xs[LINES + 1], ys[LINES + 1];
    u8 cx[LINES], cy[LINES];
    Band band[LINES], both[LINES]; // both[i]: band i with the next
    float gain[LINES];
    const int nx = split(s, wrap[0], xs, cx), ny = split(t, wrap[1], ys, cy);
    int x, y, i, count = 0, n = 0;

    *share = 0.0f;
    if (nx == 0 || ny == 0) {
        return -1;
    }
    for (y = 0; y < ny; y++) {
        u64 mask = 0;

        for (x = 0; x < nx; x++) {
            mask |= (u64) ((cells[cy[y]] >> cx[x]) & 1) << x;
        }
        if (count != 0 && band[count - 1].mask == mask) {
            band[count - 1].y1 = y + 1;
        } else {
            band[count++] = (Band) { mask, y, y + 1, 0, 0.0f };
        }
    }
    for (i = 0; i < count; i++) {
        band_measure(&band[i], xs, ys, nx, pixels);
    }
    // Two bands become one, the best two first, as long as the vertices saved cost more than the pixels added.
    for (i = 0; i < count - 1; i++) {
        gain[i] = -1e30f;
        both[i].y0 = -1;
    }
    while (count > 1) {
        int best = -1;

        for (i = 0; i < count - 1; i++) {
            if (both[i].y0 != band[i].y0 || both[i].y1 != band[i + 1].y1) {
                both[i] = (Band) { band[i].mask | band[i + 1].mask, band[i].y0, band[i + 1].y1, 0, 0.0f };
                band_measure(&both[i], xs, ys, nx, pixels);
                gain[i] = (float) (band[i].runs + band[i + 1].runs - both[i].runs) * 4.0f * CUT_VERTEX -
                          (both[i].area - band[i].area - band[i + 1].area) * pixels;
            }
            if (gain[i] > 0.0f && (best < 0 || gain[i] > gain[best])) {
                best = i;
            }
        }
        if (best < 0) {
            break;
        }
        band[best] = both[best];
        count--;
        for (i = best + 1; i < count; i++) {
            band[i] = band[i + 1];
        }
        for (i = best; i < count - 1; i++) {
            both[i] = both[i + 1];
            gain[i] = gain[i + 1];
        }
        if (best < count - 1) {
            both[best].y0 = -1;
        }
    }
    for (i = 0; i < count; i++) {
        const Band* b = &band[i];

        for (x = 0; x < nx; x++) {
            const int from = x;

            if (!((b->mask >> x) & 1)) {
                continue;
            }
            while (x < nx && ((b->mask >> x) & 1)) {
                x++;
            }
            if (n == CUT_RECTS) {
                return -1;
            }
            out[n] = (CutRect) { xs[from], ys[b->y0], xs[x], ys[b->y1] };
            *share += (out[n].x1 - out[n].x0) * (out[n].y1 - out[n].y0);
            n++;
        }
    }
    return n;
}

// The corners of the rectangles above or below r[j] (their y1 is its y0, or the other way) go into its side there, from x0
// to x1. Rectangles alike in y come in order of x. The number of vertices, or -1.
static int mesh_side(const CutRect* r, int n, int j, bool below, bool joined, CutMesh* m)
{
    const float y = below ? r[j].y1 : r[j].y0;
    int i, k, count = 0;

    if (m->nverts + 2 > CUT_MESH_VERTS) {
        return -1;
    }
    m->at[m->nverts][0] = r[j].x0;
    m->at[m->nverts + count++][1] = y;
    for (i = 0; i < n && joined; i++) {
        if ((below ? r[i].y0 : r[i].y1) != y) {
            continue;
        }
        for (k = 0; k < 2; k++) {
            const float x = k ? r[i].x1 : r[i].x0;

            if (x > r[j].x0 && x < r[j].x1) {
                if (m->nverts + (u32) count + 2 > CUT_MESH_VERTS) {
                    return -1;
                }
                m->at[m->nverts + (u32) count][0] = x;
                m->at[m->nverts + (u32) count++][1] = y;
            }
        }
    }
    m->at[m->nverts + (u32) count][0] = r[j].x1;
    m->at[m->nverts + (u32) count++][1] = y;
    m->nverts += (u32) count;
    return count;
}

bool cut_mesh(const CutRect* r, int n, bool joined, CutMesh* m)
{
    int j;

    m->nverts = 0;
    m->nidx = 0;
    for (j = 0; j < n; j++) {
        const u32 top = m->nverts;
        const int nt = mesh_side(r, n, j, false, joined, m);
        const u32 low = m->nverts;
        const int nl = nt < 0 ? -1 : mesh_side(r, n, j, true, joined, m);
        int a = 0, b = 0;

        if (nl < 0) {
            return false;
        }
        // From one end to the other, on the side whose next vertex comes first.
        while (a < nt - 1 || b < nl - 1) {
            const bool on_top = b == nl - 1 || (a < nt - 1 && m->at[top + (u32) a + 1][0] <= m->at[low + (u32) b + 1][0]);
            u16* t = m->idx + m->nidx;

            t[0] = (u16) (top + (u32) a);
            t[1] = (u16) (on_top ? top + (u32) a + 1 : low + (u32) b + 1);
            t[2] = (u16) (low + (u32) b);
            a += on_top;
            b += !on_top;
            m->nidx += 3;
        }
    }
    return true;
}
