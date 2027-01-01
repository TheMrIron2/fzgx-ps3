// gx/jets.c against a model of the RSX, whose times are known three pictures late.
#include <stdarg.h>
#include <stdio.h>

#include "../gx/jets.h"

#define A_FAR 15.0f
#define A_NEAR 5.0f

static int errors, changes;
static float far, near;

void ps3_log(const char* format, ...) {}

static void check(int ok, const char* what)
{
    if (!ok) {
        errors++;
        printf("wrong: %s (far %.2f, near %.2f)\n", what, far, near);
    }
}

// n pictures that take rest us and the jets' time. real: what their time is of the estimate's.
static void run(int n, unsigned rest, float far_screens, float near_screens, float real, unsigned samples)
{
    static unsigned late[3];
    static int up[2];
    const float screen = samples == 4 ? 3000.0f : samples == 2 ? 1500.0f : 800.0f;
    int i, k;

    changes = 0;
    for (i = 0; i < n; i++) {
        const float t[2] = { ps3_jets_thin(A_FAR), ps3_jets_thin(A_NEAR) };
        const unsigned us = late[i % 3];

        // Only when it is all gone is a sprite not drawn.
        late[i % 3] = rest + (unsigned) ((far_screens * (t[0] >= 1.0f ? 0.5f : 1.0f) + near_screens * (t[1] >= 1.0f ? 0.5f : 1.0f)) *
                                         screen * real);
        ps3_jets_area(far_screens, A_FAR);
        ps3_jets_area(near_screens, A_NEAR);
        jets_step(us, samples, 2073);
        far = ps3_jets_thin(A_FAR);
        near = ps3_jets_thin(A_NEAR);
        check(near <= far, "near ones after the far ones");
        for (k = 0; k < 2; k++) {
            const float now = k == 0 ? far : near;

            check(now - t[k] <= 0.126f && t[k] - now <= 0.032f, "a step of the fade");
            if (t[k] != now && (now > t[k]) != up[k]) {
                up[k] = !up[k];
                changes++;
            }
        }
    }
}

int main(void)
{
    float real, share;
    unsigned rest;

    run(300, 8000, 0.3f, 0.3f, 1.0f, 4);
    check(far == 0.0f && near == 0.0f, "all of them with time left");
    run(60, 13100, 0.3f, 0.3f, 1.0f, 4);
    check(far == 1.0f && near == 0.0f, "only the far ones where that is enough");
    run(60, 14300, 0.3f, 0.3f, 1.0f, 4);
    check(far == 1.0f && near == 1.0f, "the near ones too where it is not");
    check(jets_to_save(4, 2073) == 0, "nothing more to save");
    run(65, 11600, 0.3f, 0.3f, 1.0f, 4);
    run(40, 11600, 0.3f, 0.3f, 1.0f, 4);
    check(far == 1.0f && near == 0.0f, "the near ones come back first");
    run(300, 9000, 0.3f, 0.3f, 1.0f, 4);
    check(far == 0.0f && near == 0.0f, "all again");
    run(300, 15500, 0.01f, 0.01f, 1.0f, 4);
    check(far == 0.0f && near == 0.0f, "small jets stay, as they are not the load");
    check(jets_to_save(4, 2073) < 150, "little to save");
    run(300, 15500, 0.0f, 0.0f, 1.0f, 2);
    check(far == 0.0f && near == 0.0f, "no jets");
    run(60, 14200, 0.0f, 0.6f, 1.0f, 2);
    check(near == 1.0f, "near ones alone, with two samples too");
    run(300, 5000, 0.3f, 0.3f, 1.0f, 2);
    jets_halve();
    run(20, 11500, 0.3f, 0.3f, 1.0f, 4);
    check(far == 1.0f && near == 1.0f, "half when asked for");
    // At a steady load they settle, also where the estimate is wrong by half or by double.
    for (share = 0.0f; share <= 1.0f; share += 0.25f) {
        for (real = 0.5f; real <= 2.0f; real *= 2.0f) {
            for (rest = 6000; rest <= 17000; rest += 100) {
                run(400, rest, 0.6f * share, 0.6f * (1.0f - share), real, 4);
                run(2000, rest, 0.6f * share, 0.6f * (1.0f - share), real, 4);
                check(changes == 0, "no change at a steady load");
            }
        }
    }
    printf("%s\n", errors == 0 ? "PASS" : "FAIL");
    return errors != 0;
}
