/* Runs the tests of the GCC patches on a PS3, and shows the results in a system dialog. Also writes them to
   /dev_hdd0/tmp/ps3toolchain-tests.txt. This file has 8-byte pointers, as all of PSL1GHT; the tests do not. */
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <rsx/rsx.h>
#include <sysutil/msg.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>

#define TESTS(X) \
    X(mptr32_O0) X(mptr32_O2) X(mptr32_Os) X(mlong32_O0) X(mlong32_O2) X(mlong32_Os) X(helpers_Os) X(helpers_mptr32_Os)
#define DECLARE(name) int test_##name(void);
TESTS(DECLARE)
#define ENTRY(name) { #name, test_##name },
static const struct { const char *name; int (*run)(void); } tests[] = { TESTS(ENTRY) };

static char text[512];
static volatile int closed, quit;
static gcmContextData *context;
static u32 *buffers[2];
static videoResolution screen;

static void add(const char *fmt, ...)
{
    size_t used = strlen(text);
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text + used, sizeof(text) - used, fmt, ap);
    va_end(ap);
}

/* The tests' printf: only their FAIL lines matter here. */
int test_printf(const char *fmt, ...)
{
    char line[160];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (strncmp(line, "FAIL line", 9) == 0) {
        add("  %.60s\n", line);
    }
    return 0;
}

static void on_dialog(msgButton button, void *user)
{
    closed = 1;
}

static void on_system(u64 status, u64 param, void *user)
{
    if (status == SYSUTIL_EXIT_GAME) {
        quit = 1;
    }
}

static void init_screen(void)
{
    videoState state;
    videoConfiguration config;
    u32 i, offset, pitch;

    rsxInit(&context, 0x100000, 32 << 20, memalign(1 << 20, 32 << 20));
    videoGetState(0, 0, &state);
    videoGetResolution(state.displayMode.resolution, &screen);
    pitch = screen.width * 4;
    memset(&config, 0, sizeof(config));
    config.resolution = state.displayMode.resolution;
    config.format = VIDEO_BUFFER_FORMAT_XRGB;
    config.pitch = pitch;
    videoConfigure(0, &config, NULL, 0);
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    for (i = 0; i < 2; i++) {
        buffers[i] = rsxMemalign(64, screen.height * pitch);
        rsxAddressToOffset(buffers[i], &offset);
        gcmSetDisplayBuffer(i, offset, pitch, screen.width, screen.height);
    }
}

int main(void)
{
    u32 i, n, frame, failed = 0, count = sizeof(tests) / sizeof(tests[0]), color;
    FILE *f;

    init_screen();
    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_system, NULL);
    add("ps3toolchain GCC patches (%s)\n", __VERSION__);
    for (i = 0; i < count; i++) {
        int bad;

        printf("%s\n", tests[i].name);
        bad = tests[i].run();
        failed += bad != 0;
        add("%s %s\n", bad ? "FAIL" : "PASS", tests[i].name);
    }
    if (failed) {
        add("%u of %u FAILED", failed, count);
    } else {
        add("All %u passed", count);
    }
    printf("%s\n", text);
    f = fopen("/dev_hdd0/tmp/ps3toolchain-tests.txt", "w");
    if (f != NULL) {
        fprintf(f, "%s\n", text);
        fclose(f);
    }

    color = failed ? 0x00600000 : 0x00006000;
    for (i = 0; i < 2; i++) {
        for (n = 0; n < (u32) screen.width * screen.height; n++) {
            buffers[i][n] = color;
        }
    }
    msgDialogOpen2(MSG_DIALOG_NORMAL | MSG_DIALOG_BTN_TYPE_OK, text, on_dialog, NULL, NULL);
    gcmResetFlipStatus();
    for (frame = 0; !closed && !quit; frame++) {
        sysUtilCheckCallback();
        gcmSetFlip(context, frame & 1);
        rsxFlushBuffer(context);
        gcmSetWaitFlip(context);
        while (gcmGetFlipStatus() != 0 && !quit) {
            usleep(200);
            sysUtilCheckCallback();
        }
        gcmResetFlipStatus();
    }
    msgDialogAbort();
    gcmSetWaitFlip(context);
    rsxFinish(context, 1);
    return 0;
}
