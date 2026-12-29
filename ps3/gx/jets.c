// See jets.h.
#include "jets.h"

#include <stdbool.h>

#include "../os/udplog.h"

#define BUSY 14500 // us, of 16,683: before Auto takes samples away (multi_adapt in backend.c)
#define FREE 13000 // with all sprites
#define CALM 60    // pictures in a row with that much time
#define WORTH 150  // us: less is not worth the change
#define MOST 1500  // us: an estimate is not trusted beyond this
#define FADE_HALF 8 // pictures
#define FADE_ALL 32

static volatile uint32_t drawn; // thousandths of screens, all so far; only the game's thread writes it
static volatile float thin;
static bool half;
static uint32_t seen, area, calm; // area: of a picture, 16 times, the mean of some 8
static uint32_t pictures, halved, changes;

float ps3_jets_thin(void)
{
    return thin;
}

void ps3_jets_area(float screens)
{
    drawn += (uint32_t) (screens * 1000.0f);
}

// A screen of added light at 1920x1080 takes some 3 ms with four samples (Fire Field's eruption on the PS3).
static uint32_t saving(uint32_t samples, uint32_t kpixels)
{
    const uint32_t screen = samples == 4 ? 3000 : samples == 2 ? 1500 : 800;
    const uint32_t us = area / 16 * (screen * kpixels / 2073) / 1000 / 2;

    return us < MOST ? us : MOST;
}

uint32_t jets_to_save(uint32_t samples, uint32_t kpixels)
{
    return half ? 0 : saving(samples, kpixels);
}

void jets_halve(void)
{
    changes += !half;
    half = true;
    calm = 0;
}

void jets_step(uint32_t us, uint32_t samples, uint32_t kpixels)
{
    const uint32_t now = drawn;
    float t = thin;

    area = area - area / 8 + (now - seen) * 2;
    seen = now;
    if (us != 0) {
        const uint32_t less = saving(samples, kpixels);

        if (!half) {
            if (us > BUSY && less >= WORTH) {
                jets_halve();
            }
        } else {
            // Also when the jets have become too small to help.
            calm = us + less < FREE || less < WORTH / 2 ? calm + 1 : 0;
            if (calm >= CALM) {
                half = false;
                changes++;
            }
        }
    }
    t += half ? 1.0f / FADE_HALF : -1.0f / FADE_ALL;
    thin = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;

    halved += half;
    if (++pictures % 1800 == 0) {
        ps3_log("jets by load: %u changes, %u of %u pictures with half; now %u thousandths of a screen, %u us to save\n",
                (unsigned) changes, (unsigned) halved, (unsigned) pictures, (unsigned) (area / 16),
                (unsigned) saving(samples, kpixels));
    }
}
