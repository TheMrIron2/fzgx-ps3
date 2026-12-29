// gx/jets.c against a model of the RSX, whose times are known three pictures late.
#include <stdarg.h>
#include <stdio.h>

#include "../gx/jets.h"

static int errors, changes;
static float last;

void ps3_log(const char* format, ...) {}

static void check(int ok, const char* what)
{
    if (!ok) {
        errors++;
        printf("wrong: %s (%.2f)\n", what, ps3_jets_thin());
    }
}

// n pictures that take rest us and the jets' time. real: what their time is of the estimate's.
static void run(int n, unsigned rest, float screens, float real, unsigned samples)
{
    static unsigned late[3];
    static int up;
    const float screen = samples == 4 ? 3000.0f : samples == 2 ? 1500.0f : 800.0f;
    int i;

    changes = 0;
    for (i = 0; i < n; i++) {
        const float t = ps3_jets_thin();
        const unsigned us = late[i % 3];

        // Only when it is all gone is a sprite not drawn.
        late[i % 3] = rest + (unsigned) (screens * screen * real * (t >= 1.0f ? 0.5f : 1.0f));
        ps3_jets_area(screens);
        jets_step(us, samples, 2073);
        check(ps3_jets_thin() - t <= 0.126f && t - ps3_jets_thin() <= 0.032f, "a step of the fade");
        if (t != ps3_jets_thin() && (ps3_jets_thin() > t) != up) {
            up = !up;
            changes++;
        }
    }
    last = ps3_jets_thin();
}

int main(void)
{
    float real;
    unsigned rest;

    run(300, 8000, 0.6f, 1.0f, 4);
    check(last == 0.0f, "all of them with time left");
    run(60, 13500, 0.6f, 1.0f, 4);
    check(last == 1.0f, "half in a busy scene");
    check(jets_to_save(4, 2073) == 0, "nothing more to save");
    run(200, 9000, 0.6f, 1.0f, 4);
    check(last == 0.0f, "all again");
    run(300, 15500, 0.02f, 1.0f, 4);
    check(last == 0.0f, "small jets stay, as they are not the load");
    check(jets_to_save(4, 2073) < 150, "little to save");
    run(300, 15500, 0.0f, 1.0f, 2);
    check(last == 0.0f, "no jets");
    run(60, 14200, 0.6f, 1.0f, 2);
    check(last == 1.0f, "half with two samples too");
    run(300, 5000, 0.6f, 1.0f, 2);
    run(3, 5000, 0.6f, 1.0f, 2);
    jets_halve();
    run(20, 11500, 0.6f, 1.0f, 4);
    check(last == 1.0f, "half when asked for");
    // At a steady load they settle, also where the estimate is wrong by half or by double.
    for (real = 0.5f; real <= 2.0f; real *= 2.0f) {
        for (rest = 6000; rest <= 17000; rest += 100) {
            run(200, rest, 0.6f, real, 4);
            run(2000, rest, 0.6f, real, 4);
            check(changes == 0, "no change at a steady load");
        }
    }
    printf("%s\n", errors == 0 ? "PASS" : "FAIL");
    return errors != 0;
}
