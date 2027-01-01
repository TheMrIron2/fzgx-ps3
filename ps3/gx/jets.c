// See jets.h.
#include "jets.h"

#include <stdbool.h>

#include "../os/udplog.h"

#define BUSY 14500 // us, of 16,683: before Auto takes samples away (multi_adapt in backend.c)
#define FREE 13000 // with the sprites that would come back
#define CALM 60    // pictures in a row with that much time
#define WORTH 150  // us: less is not worth the change
#define MOST 1500  // us: an estimate is not trusted beyond this
#define FADE_HALF 8 // pictures
#define FADE_ALL 32
#define WAIT 12    // pictures: the fade, and until its times are known

enum { FAR, NEAR, KINDS };

static volatile uint32_t drawn[KINDS]; // thousandths of screens, all so far; only the game's thread writes it
static volatile float thin[KINDS];
static int halves; // 0: none, 1: the far ones, 2: all
static uint32_t seen[KINDS], area[KINDS], calm, wait; // area: of a picture, 16 times, the mean of some 8
static uint32_t pictures, halved[KINDS], changes;

static int kind(float away)
{
    return away > JETS_FAR ? FAR : NEAR;
}

float ps3_jets_thin(float away)
{
    return thin[kind(away)];
}

void ps3_jets_area(float screens, float away)
{
    drawn[kind(away)] += (uint32_t) (screens * 1000.0f);
}

// What half of the sprites take. A screen of added light at 1920x1080 takes some 3 ms with four samples (Fire Field's eruption on
// the PS3).
static uint32_t saving(uint32_t of, uint32_t samples, uint32_t kpixels)
{
    const uint32_t screen = samples == 4 ? 3000 : samples == 2 ? 1500 : 800;
    const uint32_t us = of / 16 * (screen * kpixels / 2073) / 1000 / 2;

    return us < MOST ? us : MOST;
}

uint32_t jets_to_save(uint32_t samples, uint32_t kpixels)
{
    return halves == 2 ? 0 : saving(area[NEAR] + (halves == 0 ? area[FAR] : 0), samples, kpixels);
}

static void change(int to)
{
    changes += halves != to;
    halves = to;
    calm = 0;
    wait = WAIT;
}

void jets_halve(void)
{
    change(2);
}

void jets_step(uint32_t us, uint32_t samples, uint32_t kpixels)
{
    int i;

    for (i = 0; i < KINDS; i++) {
        const uint32_t now = drawn[i];

        area[i] = area[i] - area[i] / 8 + (now - seen[i]) * 2;
        seen[i] = now;
    }
    wait -= wait != 0;
    if (us != 0) {
        const uint32_t far = saving(area[FAR], samples, kpixels), all = saving(area[FAR] + area[NEAR], samples, kpixels);

        if (us > BUSY && wait == 0 && halves == 0 && far >= WORTH && us - far <= BUSY) {
            // The far ones alone make up for it.
            change(1);
        } else if (us > BUSY && wait == 0 && halves < 2 && (halves == 0 ? all : all - far) >= WORTH) {
            change(2);
        } else if (halves != 0) {
            const uint32_t back = halves == 2 ? all - far : far;

            // Also when the jets have become too small to help.
            calm = us + back < FREE || back < WORTH / 2 ? calm + 1 : 0;
            if (calm >= CALM) {
                change(halves - 1);
            }
        }
    }
    for (i = 0; i < KINDS; i++) {
        const float t = thin[i] + (halves > i ? 1.0f / FADE_HALF : -1.0f / FADE_ALL);

        thin[i] = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        halved[i] += halves > i;
    }
    if (++pictures % 1800 == 0) {
        ps3_log("jets by load: %u changes, of %u pictures %u with half of the far ones, %u of all; now %u and %u thousandths of a "
                "screen, far and near, %u us to save\n",
                (unsigned) changes, (unsigned) pictures, (unsigned) halved[FAR], (unsigned) halved[NEAR], (unsigned) (area[FAR] / 16),
                (unsigned) (area[NEAR] / 16), (unsigned) saving(area[FAR] + area[NEAR], samples, kpixels));
    }
}
