// How long antialiasing on SPUs takes for a 1920x1080 picture on a real PS3, and what the RSX needs to hand the picture over.
// The results go to the PC's log (tools/ps3log.py), /dev_hdd0/tmp/aa-test.txt and a dialog. After it the screen shows the
// test picture, without and with antialiasing in turn, until the game is quit.
#include <malloc.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <net/net.h>
#include <netinet/in.h>
#include <ppu-asm.h>
#include <rsx/rsx.h>
#include <sys/process.h>
#include <sys/socket.h>
#include <sys/spu.h>
#include <sys/systime.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/msg.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>

#include "mlaa.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { MOST = 5, REPEATS = 20, SIZE = PITCH * HEIGHT, IO = 48 << 20, LABEL = 100, NEVER = 255 };

extern const u8 aa_spu_elf[];
static gcmContextData* context;
static videoResolution screen;
static u32 *buffers[2], offsets[2], local, frame, label;
static u32 *scene, *half_done, *done;
static Job jobs[MOST];
static sysSpuImage image;
static FILE* file;
static int sock = -1;
static struct sockaddr_in to_pc;
static char text[1024];
static volatile int quit, closed;

static void note(int show, const char* fmt, ...)
{
    char s[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(s, sizeof(s), fmt, ap);
    va_end(ap);
    strcat(s, "\n");
    if (sock >= 0) {
        sendto(sock, s, strlen(s), 0, (struct sockaddr*) &to_pc, sizeof(to_pc));
    }
    if (file != NULL) {
        fputs(s, file);
        fflush(file);
    }
    if (show && strlen(text) + strlen(s) < sizeof(text)) {
        strcat(text, s);
    }
}

static void on_system(u64 status, u64 param, void* user)
{
    quit |= status == SYSUTIL_EXIT_GAME;
}

static void on_dialog(msgButton button, void* user)
{
    closed = 1;
}

static double milliseconds(u64 ticks)
{
    return ticks * 1000.0 / sysGetTimebaseFrequency();
}

// One direction, with n SPUs. The milliseconds for a picture, by the slowest SPU.
static double pass(const u32* from, u32* to, int columns, int n, int threshold, double* waits, u32* runs)
{
    sysSpuThreadGroupAttribute group_attr = { 0 };
    sys_spu_group_t group;
    sys_spu_thread_t thread;
    u32 cause, status, slowest = 0, waited = 0;
    int i;
    s32 r;

    sysSpuThreadGroupAttributeInitialize(group_attr);
    sysSpuThreadGroupAttributeName(group_attr, "aa");
    r = sysSpuThreadGroupCreate(&group, n, 100, &group_attr);
    *runs = 0;
    for (i = 0; i < n && r == 0; i++) {
        sysSpuThreadAttribute attr = { 0 };
        sysSpuThreadArgument arg = { 0 };

        jobs[i] = (Job) { (u32) (uintptr_t) from, (u32) (uintptr_t) to, columns, i, n, threshold, REPEATS };
        sysSpuThreadAttributeInitialize(attr);
        sysSpuThreadAttributeName(attr, "aa");
        sysSpuThreadArgumentInitialize(arg);
        arg.arg0 = (uintptr_t) &jobs[i];
        r = sysSpuThreadInitialize(&thread, group, i, &image, &attr, &arg);
    }
    __asm__ volatile("sync");
    r = r != 0 ? r : sysSpuThreadGroupStart(group);
    r = r != 0 ? r : sysSpuThreadGroupJoin(group, &cause, &status);
    if (r != 0) {
        note(1, "SPU error %08x with %d SPUs", (u32) r, n);
        return 0;
    }
    sysSpuThreadGroupDestroy(group);
    for (i = 0; i < n; i++) {
        slowest = jobs[i].ticks > slowest ? jobs[i].ticks : slowest;
        waited += jobs[i].wait;
        *runs += jobs[i].runs;
    }
    *waits = milliseconds(waited) / n / REPEATS;
    return milliseconds(slowest) / REPEATS;
}

static u32 noise(void)
{
    static u32 s = 1;

    s ^= s << 13;
    s ^= s >> 17;
    return s ^= s << 5;
}

static void triangle(const float p[3][2], u32 color, int rough)
{
    float a = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]);
    int x, y, i, x0 = WIDTH, x1 = 0, y0 = HEIGHT, y1 = 0;

    for (i = 0; i < 3; i++) {
        x0 = fminf(x0, p[i][0]), x1 = fmaxf(x1, p[i][0] + 1);
        y0 = fminf(y0, p[i][1]), y1 = fmaxf(y1, p[i][1] + 1);
    }
    for (y = y0 < 0 ? 0 : y0; y < (y1 < HEIGHT ? y1 : HEIGHT); y++) {
        for (x = x0 < 0 ? 0 : x0; x < (x1 < WIDTH ? x1 : WIDTH); x++) {
            for (i = 0; i < 3; i++) {
                const float *b = p[i], *c = p[(i + 1) % 3];

                if (((c[0] - b[0]) * (y + 0.5f - b[1]) - (c[1] - b[1]) * (x + 0.5f - b[0])) * a < 0) {
                    break;
                }
            }
            if (i == 3) {
                scene[y * WIDTH + x] = color + (rough ? (noise() % rough) * 0x010101 : 0);
            }
        }
    }
}

// Shapes over a sky. 300 smooth ones have about as many edges as a race: 56,000, against 84,000 in one of Mute City.
static void draw_scene(int count, int rough)
{
    int i, k, x, y;

    for (y = 0; y < HEIGHT; y++) {
        for (x = 0; x < WIDTH; x++) {
            scene[y * WIDTH + x] = 0x102040 + (y * 100 / HEIGHT) * 0x010101;
        }
    }
    for (i = 0; i < count; i++) {
        const float size = i < 40 ? 700 : 60 + noise() % 160, cx = noise() % WIDTH, cy = noise() % HEIGHT;
        float p[3][2];

        for (k = 0; k < 3; k++) {
            p[k][0] = cx + (float) (noise() % 1000) / 1000 * size - size / 2;
            p[k][1] = cy + (float) (noise() % 1000) / 1000 * size - size / 2;
        }
        triangle((const float(*)[2]) p, noise() & 0xBFBFBF, rough);
    }
    // The hardest edges of a race: thin lines, near to level.
    for (i = 0; i < 24; i++) {
        const float y = 80 + i * 40, d = i * 3 - 30;
        const float p[2][3][2] = { { { 100, y }, { 1800, y + d }, { 1800, y + d + 3 } }, { { 100, y }, { 1800, y + d + 3 }, { 100, y + 3 } } };

        triangle(p[0], 0xE0E0E0, 0);
        triangle(p[1], 0xE0E0E0, 0);
    }
}

static void finish(void)
{
    rsxSetWriteBackendLabel(context, LABEL, ++label);
    rsxFlushBuffer(context);
    while (*(vu32*) gcmGetLabelAddress(LABEL) != label) {
        usleep(30);
    }
}

// The RSX's copy of a picture, in milliseconds.
static double copy_time(int mode, u32 to, u32 from)
{
    const volatile gcmReportData* r = gcmGetReportDataAddress(0);
    int i;

    finish();
    rsxSetTimeStamp(context, 0);
    for (i = 0; i < REPEATS; i++) {
        rsxSetTransferData(context, mode, to, PITCH, from, PITCH, PITCH, HEIGHT);
    }
    rsxSetWaitForIdle(context);
    rsxSetTimeStamp(context, 1);
    finish();
    return (r[1].timer - r[0].timer) / 1e6 / REPEATS;
}

static void show(const u32* picture)
{
    u32 from;

    rsxAddressToOffset((void*) picture, &from);
    // In the screen's middle, or its first part on a smaller one.
    rsxSetTransferData(context, GCM_TRANSFER_MAIN_TO_LOCAL, offsets[frame], screen.width * 4, from, PITCH,
                       (screen.width < WIDTH ? screen.width : WIDTH) * 4, screen.height < HEIGHT ? screen.height : HEIGHT);
    finish();
    gcmResetFlipStatus();
    gcmSetFlip(context, frame);
    rsxFlushBuffer(context);
    gcmSetWaitFlip(context);
    frame ^= 1;
    while (gcmGetFlipStatus() != 0 && !quit) {
        usleep(200);
        sysUtilCheckCallback();
    }
}

static void init_screen(void* io)
{
    videoState state;
    videoConfiguration config;
    int i;

    rsxInit(&context, 0x100000, IO, io);
    videoGetState(0, 0, &state);
    videoGetResolution(state.displayMode.resolution, &screen);
    memset(&config, 0, sizeof(config));
    config.resolution = state.displayMode.resolution;
    config.format = VIDEO_BUFFER_FORMAT_XRGB;
    config.pitch = screen.width * 4;
    config.aspect = state.displayMode.aspect;
    videoConfigure(0, &config, NULL, 0);
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    for (i = 0; i < 2; i++) {
        buffers[i] = rsxMemalign(64, screen.height * config.pitch);
        memset(buffers[i], 0, screen.height * config.pitch);
        rsxAddressToOffset(buffers[i], &offsets[i]);
        gcmSetDisplayBuffer(i, offsets[i], config.pitch, screen.width, screen.height);
    }
    rsxAddressToOffset(rsxMemalign(4096, SIZE), &local);
}

static void measure(const char* name, int full)
{
    int n;

    for (n = full ? 1 : MOST; n <= MOST; n++) {
        double w0, w1, e0 = 0, e1 = 0, a, b;
        u32 r0, r1;

        if (n == 1) {
            e0 = pass(scene, half_done, 0, n, NEVER, &w0, &r0);
            e1 = pass(half_done, done, 1, n, NEVER, &w1, &r1);
            note(0, "aa: %s, 1 SPU, finding edges only: rows %.2f ms (DMA %.2f), columns %.2f ms (DMA %.2f)", name, e0, w0, e1, w1);
        }
        a = pass(scene, half_done, 0, n, 24, &w0, &r0);
        b = pass(half_done, done, 1, n, 24, &w1, &r1);
        note(n != 2 && n != 4, "%s, %d SPU%s: %.1f ms", name, n, n > 1 ? "s" : "", a + b);
        note(0, "aa: rows %.2f ms (DMA %.2f, %u edges), columns %.2f ms (DMA %.2f, %u edges)", a, w0, r0, b, w1, r1);
        sysUtilCheckCallback();
    }
}

int main(int argc, char** argv)
{
    void* io = memalign(1 << 20, IO);
    char path[256];
    FILE* f;
    s32 r;
    u32 in;

    sysModuleLoad(SYSMODULE_NET);
    netInitialize();
#ifdef LOG_IP
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&to_pc, 0, sizeof(to_pc));
    to_pc.sin_len = sizeof(to_pc); // PSL1GHT-fixes: sendto needs it
    to_pc.sin_family = AF_INET;
    to_pc.sin_port = htons(18194);
    to_pc.sin_addr.s_addr = inet_addr(LOG_IP);
#endif
    file = fopen("/dev_hdd0/tmp/aa-test.txt", "w");
    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_system, NULL);
    init_screen(io);
    // Behind the command buffer. The program may read a little before the first picture.
    scene = (u32*) ((char*) io + (2 << 20));
    half_done = (u32*) ((char*) scene + (10 << 20));
    done = (u32*) ((char*) half_done + (10 << 20));
    note(0, "aa: test of antialiasing on SPUs, 1920x1080, %d pictures each", REPEATS);

    rsxAddressToOffset(scene, &in);
    note(1, "RSX copy to main memory: %.2f ms", copy_time(GCM_TRANSFER_LOCAL_TO_MAIN, in, local));
    note(1, "RSX copy back: %.2f ms", copy_time(GCM_TRANSFER_MAIN_TO_LOCAL, local, in));

    r = sysSpuInitialize(6, 0);
    r = sysSpuImageImport(&image, aa_spu_elf, SPU_IMAGE_PROTECT);
    if (r != 0) {
        note(1, "The SPU program was not loaded: %08x", (u32) r);
    }
    draw_scene(1500, 60);
    measure("Hard scene", 1);
    draw_scene(300, 0);
    measure("Like a race", 1);
    // A picture of the game, if there is one beside the program: 1920x1080, X8R8G8B8.
    snprintf(path, sizeof(path), "%s", argc > 0 && argv != NULL ? argv[0] : "");
    if (strrchr(path, '/') != NULL) {
        strcpy(strrchr(path, '/') + 1, "in.raw");
        f = fopen(path, "rb");
        if (f != NULL && fread(scene, 1, SIZE, f) == SIZE) {
            measure("Game", 1);
            fclose(f);
            strcpy(strrchr(path, '/') + 1, "out.raw");
            f = fopen(path, "wb");
            if (f != NULL) {
                fwrite(done, 1, SIZE, f);
            }
        }
        if (f != NULL) {
            fclose(f);
        }
    }
    note(0, "aa: done");
    if (file != NULL) {
        fclose(file);
        file = NULL;
    }
    msgDialogOpen2(MSG_DIALOG_NORMAL | MSG_DIALOG_BTN_TYPE_OK, text, on_dialog, NULL, NULL);
    for (in = 0; !quit; in++) {
        show(in / 120 % 2 ? done : scene);
        sysUtilCheckCallback();
    }
    msgDialogAbort();
    finish();
    return 0;
}
