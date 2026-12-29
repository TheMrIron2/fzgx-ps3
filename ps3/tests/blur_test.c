// The motion blur (gx/blur.c and gx/blurspu.c) against a scene that is worked out point by point: a road, a machine on it that the
// eye follows, one that stands, and the sky.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../gx/blur.h"
#include "../gx/blurspu.h"

#define W 854
#define H 448
#define PITCH 860
#define ANGLE 60.0f
#define NEAR 0.1f
#define FAR 90000.0f

static uint32_t from[BLUR_HEIGHT][BLUR_WIDTH] __attribute__((aligned(128))), to[H][PITCH] __attribute__((aligned(16)));
static uint32_t depths[BLUR_HEIGHT / 2][BLUR_WIDTH / 2] __attribute__((aligned(128)));
static uint8_t what[H][W];
// On an SPU its program is before the memory, and the program's data behind.
static struct {
    uint8_t before[1 << 16], memory[BLUR_MEMORY], after[1 << 16];
} local __attribute__((aligned(128)));
#define memory local.memory
static BlurShared shared;
static BlurJob fit;
static int errors;

static void check(int ok, const char* name, double a, double b)
{
    if (!ok) {
        errors++;
        if (errors < 20) {
            printf("wrong: %s (%g, %g)\n", name, a, b);
        }
    }
}

enum { SKY, ROAD, MINE, PARKED };
static const float aspect = 4.0f / 3.0f;

// Eye heights and ways: the eye goes forward (-z) by way, and turns by turn about the y axis.
static void view(float m[12], float z, float turn)
{
    const float c = cosf(turn), s = sinf(turn);
    const float r[12] = { c, 0, -s, s * z, 0, 1, 0, -2.0f, s, 0, c, -c * z };

    memcpy(m, r, sizeof(r));
}

static void eye(const float m[12], const float p[3], float out[3])
{
    int i;

    for (i = 0; i < 3; i++) {
        out[i] = m[i * 4] * p[0] + m[i * 4 + 1] * p[1] + m[i * 4 + 2] * p[2] + m[i * 4 + 3];
    }
}

static void screen(const float e[3], double* x, double* y)
{
    const double t = tan(ANGLE * M_PI / 360.0);

    *x = (e[0] / (-e[2] * t * aspect) + 1.0) * W / 2;
    *y = (1.0 - e[1] / (-e[2] * t)) * H / 2;
}

static void machine(int i, float z, float x)
{
    const float m[12] = { 1, 0, 0, x, 0, 1, 0, 0.4f, 0, 0, 1, z }, center[3] = { 0, 0.3f, 0 };

    ps3_blur_machine(i, m, center, 1.0f);
}

// One picture's scene; way: what the eye and the first machine go in one picture.
static void draw(const float m[12], const float before[12], float z, float way, double want[H / 2][W / 2][2], double road[H / 2][W / 2])
{
    const double t = tan(ANGLE * M_PI / 360.0);
    int x, y, i;

    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            const double dx = ((x + 0.5) * 2 / W - 1) * t * aspect, dy = (1 - (y + 0.5) * 2 / H) * t;
            // The way of the pixel's ray in the world, whose rotation is the matrix's columns.
            const double d[3] = { m[0] * dx + m[4] * dy - m[8], m[1] * dx + m[5] * dy - m[9], m[2] * dx + m[6] * dy - m[10] };
            double k = 1e30;
            float p[3], q[3], e[3];
            int hit = SKY;

            if (d[1] < 0) {
                k = -2.0 / d[1];
                hit = ROAD;
            }
            // The machines are walls that face the eye.
            for (i = 0; i < 2; i++) {
                const double wall = i ? z - 12 : z - 5, at = (wall - z) / d[2];
                const double px = d[0] * at, py = 2 + d[1] * at, mx = i ? 3 : 0;

                if (at > 0 && at < k && fabs(px - mx) < 0.8 && py > 0.4 && py < 1.2) {
                    k = at;
                    hit = i ? PARKED : MINE;
                }
            }
            what[y][x] = (uint8_t) hit;
            from[y][x] = hit == SKY ? 0x40102030 : hit == ROAD ? 0x80808080 : hit == MINE ? 0xC0FF0000 : 0x2000FF00;
            if ((x & 1) == 0 && (y & 1) == 0) {
                const double f = FAR, n = NEAR;
                double now[2], was[2];

                depths[y / 2][x / 2] = hit == SKY ? 0xFFFFFF00u : (uint32_t) (16777215.0 * (1 + n / (f - n) - f * n / (f - n) / k)) << 8;
                depths[y / 2][x / 2] |= hit == MINE ? 1 : hit == PARKED ? 2 : 0;
                k = hit == SKY ? 90000 : k;
                p[0] = (float) (d[0] * k);
                p[1] = (float) (2 + d[1] * k);
                p[2] = (float) (z + d[2] * k);
                memcpy(q, p, sizeof(q));
                if (hit == MINE) {
                    q[2] += way;
                }
                eye(m, p, e);
                screen(e, &now[0], &now[1]);
                eye(before, q, e);
                screen(e, &was[0], &was[1]);
                want[y / 2][x / 2][0] = now[0] - was[0];
                want[y / 2][x / 2][1] = now[1] - was[1];
                // As if it stood on the course.
                eye(before, p, e);
                screen(e, &was[0], &was[1]);
                road[y / 2][x / 2] = hypot(now[0] - was[0], now[1] - was[1]);
            }
        }
    }
}

static void run(void)
{
    const uint32_t n = shared.ask.asked + 1;
    int y;

    for (y = 0; y < H; y++) {
        memcpy(to[y], from[y], W * 4);
    }
    shared.ask.from = (uint32_t) (uintptr_t) from;
    shared.ask.pitch = sizeof(from[0]);
    shared.ask.depth = (uint32_t) (uintptr_t) depths;
    shared.ask.depth_pitch = sizeof(depths[0]);
    shared.ask.to_pitch = sizeof(to[0]);
    shared.ask.to[n % 4] = (uint32_t) (uintptr_t) to;
    shared.ask.job[n % 4] = (uint32_t) (uintptr_t) &fit;
    shared.ask.asked = n;
    check(blur_spu_step((uint32_t) (uintptr_t) &shared, 0, memory) == 1 && shared.done == n, "a picture is done", shared.done, n);
    check(blur_spu_step((uint32_t) (uintptr_t) &shared, 0, memory) == 0, "only once", 0, 0);
}

static void scene(int strength, float way, float turn)
{
    static double want[H / 2][W / 2][2], road[H / 2][W / 2];
    static const double parts[] = { 0, 0.25, 0.5, 1 };
    const double most = 2.0 * BLUR_REACH * W / BLUR_WIDTH;
    float a[12], b[12];
    double worst = 0;
    int x, y, seen[4] = { 0 }, moved[4] = { 0 }, changed[4] = { 0 };
    unsigned n;

    ps3_blur_set(strength);
    view(a, way, 0);
    view(b, 0, turn);
    ps3_blur_camera(1, a, ANGLE, aspect, NEAR, FAR);
    machine(0, way - 5, 0);
    machine(1, -12, 3);
    blur_picture();
    ps3_blur_camera(1, b, ANGLE, aspect, NEAR, FAR);
    machine(0, -5, 0);
    machine(1, -12, 3);
    n = blur_picture();
    check(n != 0 && !blur_job(n)->still, "a job", n, 0);
    blur_fit(&fit, blur_job(n), W, H);
    check((fit.stand >> 2 & 1) == 0 && fit.stand >> 3 == 0x1FFFFFFF, "machines", fit.stand, 2);
    draw(b, a, 0, way, want, road);
    run();
    for (y = 0; y < H / 2; y++) {
        for (x = 0; x < W / 2; x++) {
            const uint32_t v = depths[y][x];
            double wx = want[y][x][0] * parts[strength], wy = want[y][x][1] * parts[strength], l = sqrt(wx * wx + wy * wy), off;
            const int hit = what[y * 2][x * 2];

            if (hit == MINE || hit == PARKED) {
                // One that keeps up with the eye stays sharp, all of it.
                // (The game decides by the machine's corners, so near the limit either is right.)
                if (v == 0 && l < road[y][x] * parts[strength] * 0.6) {
                    seen[hit]++;
                    continue;
                }
                check(l > road[y][x] * parts[strength] * 0.25, "a machine that keeps up is sharp", l, road[y][x]);
            }
            if (l > most) {
                wx *= most / l;
                wy *= most / l;
            }
            seen[hit]++;
            moved[hit] += v != 0;
            if (fabs(l - 1) < 0.05 || (l == 0 && v == 0)) {
                continue; // may count as still or not
            }
            off = l < 1 ? (v != 0) : fmax(fabs((int16_t) (v >> 16) / 64.0 - wx), fabs((int16_t) v / 64.0 - wy));
            worst = off > worst ? off : worst;
            check(off < 0.1 + l * 0.01, "a motion", off, l);
        }
    }
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            const uint32_t old = from[y][x], new = to[y][x];
            const int hit = what[y][x];

            check((old ^ new) >> 24 == 0, "alpha stays", old, new);
            changed[hit] += old != new;
            // Each is of one colour. What moves takes no colour from what stands, so only a machine that moves changes the road.
            if (hit == MINE && moved[MINE] == 0) {
                check(old == new, "my machine stays sharp", x, y);
            }
            if (hit == ROAD && moved[MINE] == 0) {
                check((new & 0xFF0000) <= 0x810000, "no trail of mine on the road", x, y);
            }
        }
    }
    printf("strength %d, way %g, turn %g: motions within %.3f of a pixel; moved: %d of %d sky, %d of %d road, %d of %d mine, %d of %d parked\n",
           strength, way, turn, worst, moved[0], seen[0], moved[1], seen[1], moved[2], seen[2], moved[3], seen[3]);
    check(turn != 0 || changed[MINE] == 0, "my machine has no change", changed[MINE], 0);
    check(moved[MINE] == 0 || moved[MINE] == seen[MINE], "all of my machine or nothing", moved[MINE], seen[MINE]);
    check(moved[ROAD] > seen[ROAD] / 4, "the road moves", moved[ROAD], seen[ROAD]);
    check(changed[PARKED] > 0 && moved[PARKED] == seen[PARKED], "the parked one is blurred", changed[PARKED], seen[PARKED]);
}

// A line of light on black, spread to and fro along known motions: as much light as before, over as many pixels as the motion has.
static void light(void)
{
    static const int ways[][2] = { { 3, 0 }, { 10, 0 }, { 22, 0 }, { 40, 0 }, { 0, 12 }, { -16, 0 }, { 0, -30 }, { 500, 0 }, { 0, -500 } };
    const float q[4] = { 1, 0, 0, 0 };
    int i, x, y;

    (void) q;
    for (i = 0; i < 9; i++) {
        const int vx = ways[i][0], vy = ways[i][1], all = vx != 0 ? (vx < 0 ? -vx : vx) : (vy < 0 ? -vy : vy);
        const int l = all < 2 * BLUR_REACH ? all : 2 * BLUR_REACH;
        double sum = 0;
        int lit = 0;

        memset(from, 0, sizeof(from));
        memset(depths, 0, sizeof(depths));
        memset(&fit, 0, sizeof(fit));
        fit.width = W;
        fit.height = H;
        fit.strength = 1;
        fit.most = 2 * BLUR_REACH;
        fit.owner[0] = (BlurMotion) { { { 1, 0, (float) -vx, 0 }, { 0, 1, (float) -vy, 0 }, { 0, 0, 1, 0 } } };
        for (y = 0; y < H; y++) {
            for (x = 0; x < W; x++) {
                const int at = (vx != 0 ? x : y) - 200;

                from[y][x] = at >= 0 && at < 8 ? 0xFFF0F0F0 : 0xFF000000;
            }
        }
        run();
        for (x = 100; x < 300; x++) {
            // A line across, or down; the mean of 16 beside each other, whose steps begin at different places.
            for (y = 0; y < 16; y++) {
                const uint32_t p = (vx != 0 ? to[200 + y][x] : to[x][200 + y]) & 0xFF;

                sum += p / 16.0;
                lit += p != 0;
            }
        }
        lit /= 16;
        printf("motion %d, %d: light %.1f of %d, %d pixels wide\n", vx, vy, sum, 8 * 0xF0, lit);
        check(fabs(sum - 8 * 0xF0) < 8 * 0xF0 * 0.07, "as much light", sum, 8 * 0xF0);
        // The means begin and end half a step inside.
        check(lit >= l + 8 - 3 - l / 16 && lit <= l + 8 + 3, "as wide", lit, l + 8);
    }
}

// Pictures that must have no blur.
static void none(void)
{
    float a[12], b[12];
    unsigned n;

    ps3_blur_set(3);
    view(a, 0, 0);
    view(b, 300, 0);
    ps3_blur_camera(1, a, ANGLE, aspect, NEAR, FAR);
    blur_picture();
    ps3_blur_camera(1, b, ANGLE, aspect, NEAR, FAR);
    n = blur_picture();
    check(n != 0 && blur_job(n)->still, "a view that jumps", n, 0);
    view(a, 300, 1.0f);
    ps3_blur_camera(1, a, ANGLE, aspect, NEAR, FAR);
    n = blur_picture();
    check(n != 0 && blur_job(n)->still, "a view that turns around", n, 0);
    ps3_blur_camera(2, a, ANGLE, aspect, NEAR, FAR);
    check(blur_picture() == 0, "two views", 0, 0);
    check(blur_picture() == 0, "no view", 0, 0);
    ps3_blur_camera(1, a, ANGLE, aspect, NEAR, FAR);
    n = blur_picture();
    check(n != 0 && blur_job(n)->still, "the first view", n, 0);
    ps3_blur_set(0);
    ps3_blur_camera(1, a, ANGLE, aspect, NEAR, FAR);
    check(blur_picture() == 0, "off", 0, 0);
}

int main(void)
{
    int i;

    scene(3, 3.0f, 0);
    scene(2, 3.0f, 0);
    scene(1, 6.0f, 0);
    scene(3, 6.0f, 0.03f);
    scene(3, 0.5f, -0.05f);
    light();
    none();
    for (i = 0; i < (int) sizeof(local.before); i++) {
        check(local.before[i] == 0 && local.after[i] == 0, "nothing goes beside the memory", i, local.before[i]);
    }
    printf("%s (%d wrong)\n", errors == 0 ? "PASS" : "FAIL", errors);
    return errors != 0;
}
