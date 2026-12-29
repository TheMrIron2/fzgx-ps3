// The game's side of the motion blur. See blur.h.
//
// The blur is that of a camera whose shutter is open for a part of the time between two pictures: each pixel is spread along the way
// that its point has gone on the screen. The depth gives the point, the views of both pictures the way. A machine moves by itself,
// so its points take the way of the machine: the player's own, which the camera follows, stays sharp without a rule for it.
#include "blur.h"

#include <math.h>
#include <string.h>

// A view that turns or goes farther than this in one picture has jumped: another camera, or a machine put back on the road.
#define JUMP_TURN 0.96f // the cosine of 16 degrees
#define JUMP_WAY 40.0f
#define JOBS 4
// A machine that goes on the screen less than this part of how fast the road goes there stays sharp: the player's own, and those that
// keep up with it.
#define KEEPS_UP 0.34
#define MACHINES (BLUR_FLAT - 1)

typedef struct Matrix {
    double m[3][4];
} Matrix;

typedef struct View {
    int count;
    Matrix eye;
    float angle, aspect, near, far;
} View;

typedef struct Thing {
    int seen;
    Matrix world;
    float center[3], radius;
} Thing;

static struct {
    View view;
    Thing thing[MACHINES];
} now, before;

// The parts of a job that do not depend on the picture's size: in screens from -1 to 1.
static BlurJob jobs[JOBS];
static unsigned made;
static volatile int strength;

void ps3_blur_set(int wanted)
{
    strength = wanted;
}

int blur_owned(void)
{
    return strength != 0 && now.view.count == 1;
}

static void matrix(Matrix* out, const float* m)
{
    int i;

    for (i = 0; i < 12; i++) {
        out->m[i / 4][i % 4] = m[i];
    }
}

void ps3_blur_camera(int count, const float* view, float angle, float aspect, float near, float far)
{
    now.view.count = count;
    matrix(&now.view.eye, view);
    now.view.angle = angle;
    now.view.aspect = aspect;
    now.view.near = near;
    now.view.far = far;
}

void ps3_blur_machine(int index, const float* m, const float* center, float radius)
{
    if (index >= 0 && index < MACHINES) {
        Thing* t = &now.thing[index];

        t->seen = 1;
        matrix(&t->world, m);
        memcpy(t->center, center, sizeof(t->center));
        t->radius = radius;
    }
}

static Matrix times(const Matrix* a, const Matrix* b)
{
    Matrix r;
    int i, k;

    for (i = 0; i < 3; i++) {
        for (k = 0; k < 4; k++) {
            r.m[i][k] = a->m[i][0] * b->m[0][k] + a->m[i][1] * b->m[1][k] + a->m[i][2] * b->m[2][k] + (k == 3 ? a->m[i][3] : 0.0);
        }
    }
    return r;
}

static int inverse(Matrix* out, const Matrix* a)
{
    const double(*m)[4] = a->m;
    double d = 0;
    int i, k;

    for (i = 0; i < 3; i++) {
        for (k = 0; k < 3; k++) {
            const int r = (k + 1) % 3, s = (k + 2) % 3, c = (i + 1) % 3, e = (i + 2) % 3;

            out->m[i][k] = m[r][c] * m[s][e] - m[r][e] * m[s][c];
        }
    }
    d = m[0][0] * out->m[0][0] + m[0][1] * out->m[1][0] + m[0][2] * out->m[2][0];
    if (!(fabs(d) > 1e-12)) {
        return 0;
    }
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 3; k++) {
            out->m[i][k] /= d;
        }
    }
    for (i = 0; i < 3; i++) {
        out->m[i][3] = -(out->m[i][0] * m[0][3] + out->m[i][1] * m[1][3] + out->m[i][2] * m[2][3]);
    }
    return 1;
}

static double half_height(const View* v)
{
    return tan(v->angle * (3.14159265358979 / 360.0));
}

// m takes an eye point of this picture. The rows then take (x, y, 1, q), with x and y from -1 to 1 and up: the eye point is
// (x * wide, y * high, -1) / q.
static void on_screen(float out[3][4], const Matrix* m, const View* v)
{
    const double high = half_height(v), wide = high * v->aspect;
    int i;

    for (i = 0; i < 3; i++) {
        out[i][0] = (float) (m->m[i][0] * wide);
        out[i][1] = (float) (m->m[i][1] * high);
        out[i][2] = (float) -m->m[i][2];
        out[i][3] = (float) m->m[i][3];
    }
}

// m: from this picture's eye to the last one's.
static void motion(BlurMotion* out, const Matrix* m)
{
    const double high = half_height(&before.view), wide = high * before.view.aspect;
    Matrix p;
    int k;

    for (k = 0; k < 4; k++) {
        p.m[0][k] = m->m[0][k] / wide;
        p.m[1][k] = m->m[1][k] / high;
        p.m[2][k] = -m->m[2][k];
    }
    on_screen(out->was, &p, &now.view);
}

static int jumped(const Matrix* m)
{
    const double way = m->m[0][3] * m->m[0][3] + m->m[1][3] * m->m[1][3] + m->m[2][3] * m->m[2][3];

    return !(way < JUMP_WAY * JUMP_WAY) || m->m[0][0] < JUMP_TURN || m->m[1][1] < JUMP_TURN || m->m[2][2] < JUMP_TURN;
}

// How far eye points of this picture, in half heights of the screen, go with m from the last one's eye.
static double gone(const Matrix* m, const double c[3])
{
    const double now_high = half_height(&now.view), then_high = half_height(&before.view);
    double p[3];
    int i;

    for (i = 0; i < 3; i++) {
        p[i] = m->m[i][0] * c[0] + m->m[i][1] * c[1] + m->m[i][2] * c[2] + m->m[i][3];
    }
    p[2] = p[2] < -now.view.near ? -p[2] : now.view.near;
    return hypot(c[0] / (-c[2] * now_high) - p[0] / (p[2] * then_high), c[1] / (-c[2] * now_high) - p[1] / (p[2] * then_high));
}

// Whether the machine in the box, with its own way, all but stands on the screen where the road rushes past.
static int keeps_up(const Matrix* box, const Matrix* own, const Matrix* road)
{
    double most = 0, all = 0;
    int i, r;

    for (i = 0; i < 8; i++) {
        double c[3], a, b;

        for (r = 0; r < 3; r++) {
            // The corners of the middle half, so that it turns too.
            c[r] = box->m[r][3] + (i & 1 ? 0.5 : -0.5) * box->m[r][0] + (i & 2 ? 0.5 : -0.5) * box->m[r][1] + (i & 4 ? 0.5 : -0.5) * box->m[r][2];
        }
        if (c[2] < -now.view.near) {
            a = gone(own, c);
            b = gone(road, c);
            most = a > most ? a : most;
            all = b > all ? b : all;
        }
    }
    return most < all * KEEPS_UP;
}

static int moved_far(const Matrix* a, const Matrix* b)
{
    double way = 0;
    int i;

    for (i = 0; i < 3; i++) {
        way += (a->m[i][3] - b->m[i][3]) * (a->m[i][3] - b->m[i][3]);
    }
    return !(way < JUMP_WAY * JUMP_WAY);
}

unsigned blur_picture(void)
{
    static const float parts[] = { 0.0f, 0.25f, 0.5f, 1.0f };
    const int wanted = strength;
    BlurJob* job;
    unsigned n = 0;
    int i;

    if (wanted != 0 && now.view.count == 1) {
        Matrix eye_world, way;

        n = made++ % JOBS + 1;
        job = &jobs[n - 1];
        job->stand = ~1u;
        job->still = 1;
        job->strength = parts[wanted & 3];
        if (before.view.count == 1 && inverse(&eye_world, &now.view.eye)) {
            const double near = now.view.near, far = now.view.far;

            way = times(&before.view.eye, &eye_world);
            if (!jumped(&way)) {
                job->still = 0;
                // The depth is 0xFFFFFF * (1 + near / (far - near) - far * near / (far - near) * q).
                job->q_base = (float) (16777215.0 * (1.0 + near / (far - near)));
                job->q_scale = (float) ((far - near) / (far * near) / 16777215.0);
                motion(&job->owner[0], &way);
                for (i = 0; i < MACHINES; i++) {
                    const Thing *t = &now.thing[i], *b = &before.thing[i];
                    const Matrix box = { { { t->radius, 0, 0, t->center[0] }, { 0, t->radius, 0, t->center[1] }, { 0, 0, t->radius, t->center[2] } } };
                    Matrix to_eye, world_thing, then;

                    // One that was put somewhere else stays sharp.
                    if (!t->seen || !b->seen || moved_far(&t->world, &b->world) || !inverse(&world_thing, &t->world)) {
                        continue;
                    }
                    // A point of the machine, where it was in the last picture's eye.
                    then = times(&world_thing, &eye_world);
                    then = times(&b->world, &then);
                    then = times(&before.view.eye, &then);
                    to_eye = times(&now.view.eye, &t->world);
                    to_eye = times(&to_eye, &box);
                    if (!keeps_up(&to_eye, &then, &way)) {
                        motion(&job->owner[i + 1], &then);
                        job->stand &= ~(1u << (i + 1));
                    }
                }
            }
        }
    }
    before = now;
    now.view.count = 0;
    for (i = 0; i < MACHINES; i++) {
        now.thing[i].seen = 0;
    }
    return n;
}

const BlurJob* blur_job(unsigned n)
{
    return n == 0 || n > JOBS ? NULL : &jobs[n - 1];
}

// x from -1 to 1 is 2 / w * column - 1, y is 1 - 2 / h * line.
static void columns(float m[4], float w, float h)
{
    m[2] += m[1] - m[0];
    m[0] *= 2.0f / w;
    m[1] *= -2.0f / h;
}

static void fit_motion(BlurMotion* m, float w, float h)
{
    int i, k;

    for (i = 0; i < 3; i++) {
        columns(m->was[i], w, h);
    }
    // The column of x' * w' is w / 2 * (x' * w' + w').
    for (k = 0; k < 4; k++) {
        m->was[0][k] = (m->was[0][k] + m->was[2][k]) * w * 0.5f;
        m->was[1][k] = (m->was[2][k] - m->was[1][k]) * h * 0.5f;
    }
}

void blur_fit(BlurJob* out, const BlurJob* job, uint32_t width, uint32_t height)
{
    const float w = (float) width, h = (float) height;
    int i;

    *out = *job;
    out->width = width;
    out->height = height;
    out->most = w * (2.0f * BLUR_REACH / BLUR_WIDTH);
    for (i = 0; i < BLUR_OWNERS; i++) {
        if (!(job->stand >> i & 1)) {
            fit_motion(&out->owner[i], w, h);
        }
    }
}
