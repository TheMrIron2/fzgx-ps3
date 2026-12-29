// Host test (qemu-ppc64) of where the 3D of a picture ends (backend.c's scene_end): motion blur touches the 3D only.
#include <malloc.h>

#include "../gx/backend.h"
#include "../gx/blur.h"
#include "../gx/fifo.h"
#include "../gx/gp.h"
#include "../gx/rsxdev.h"
#include "../os/intr.h"
#include "../os/mem.h"
#include "gx_api.h"
#include "gx_scene.h"
#include "test_host.h"

#define ARENA_SIZE (24 << 20)
#define FIFO_SIZE 0x40000

const u32* soft_screen(void);
extern u32 soft_width;

// The HUD over the 3D has the same pixels with motion blur and without, and the 3D has not: with one sample, two and four.
static void check_blur(void)
{
    enum { PICTURES = 3 };
    static const unsigned kinds[] = { 0, GX_RSX_MULTI, GX_RSX_MULTI | GX_RSX_MULTI4 };
    static u32 sharp[448][640];
    const unsigned all = GX_RSX_SHORT_PROGRAMS | GX_RSX_TILED | GX_RSX_ZCULL | GX_RSX_SOLID | GX_RSX_COVER | GX_RSX_VEILS | GX_RSX_CUT |
                         GX_RSX_FRESH | GX_RSX_SOME;
    int kind, on;
    u32 n, x, y;

    gx_rsx_set_size(GX_RSX_640X448, false);
    for (kind = 0; kind < 3; kind++) {
        gx_rsx_set_ways(all | kinds[kind]);
        for (on = 0; on < 2; on++) {
            u32 wrong = 0, grey = 0, other = 0;

            ps3_blur_set(on ? 3 : 0);
            for (n = 0; n < PICTURES; n++) {
                // The blurred 3D is the picture's before: the last two show the same.
                const u32 xfb = gx_scene_rush(n - (n == PICTURES - 1 && !on ? 1 : 0));

                gp_fifo_sync();
                gx_rsx_present(xfb);
            }
            for (y = 0; y < 448; y++) {
                for (x = 0; x < 640; x++) {
                    const u32 p = soft_screen()[y * soft_width + x] & 0xFFFFFF;
                    // And the sign in the 3D.
                    const bool hud = (y >= 40 && y < 72 && x >= 40 && x < 600 && (x - 40) % 32 < 16) || (y >= 188 && y < 260 && x >= 284 && x < 356);

                    if (!on) {
                        sharp[y][x] = p;
                    } else {
                        wrong += hud && p != sharp[y][x];
                        other += !hud && p != sharp[y][x];
                        grey += !hud && (p & 0xFF) > 0x20 && (p & 0xFF) < 0xE0;
                    }
                }
            }
            if (on) {
                printf("blur, kind %d: %u pixels of the HUD and the sign differ, %u of the 3D, %u of them mixed\n", kind, wrong, other, grey);
                if (wrong != 0 || grey < 100000) {
                    printf("FAIL blur\n");
                    failures++;
                }
            }
        }
    }
    ps3_blur_set(0);
    gx_rsx_set_ways(all);
}

int main(void)
{
    u8* arena = memalign(32, ARENA_SIZE);

    if (arena == NULL || !ps3_mem_add_region(arena, ARENA_SIZE)) {
        printf("FAIL: arena\n");
        return 1;
    }
    ps3_intr_init();
    if (!gx_rsx_init()) {
        printf("FAIL: gx_rsx_init\n");
        return 1;
    }
    gp_init(gx_rsx_backend(), 1 << 20);
    GXInit(arena, FIFO_SIZE);
    gx_scene_init(arena + FIFO_SIZE, ARENA_SIZE - FIFO_SIZE);
    check_blur();
    printf("%s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures != 0;
}
