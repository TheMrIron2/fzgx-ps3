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
enum { ROWS_SIZE = (DOWN + 2) * BLOCK, COLUMNS_SIZE = (DOWN + 4) * BLOCK };

extern const u8 aa_spu_elf[], quad_vpo[], quad_fpo[];
static gcmContextData* context;
static videoResolution screen;
static u32 *buffers[2], offsets[2], local, tiled, frame, label;
static void* tiled_picture;
static u32 *scene, *copied, *done;
static u8 *rows, *columns;
static Job jobs[MOST];
static Shared shared[REPEATS];
static sysSpuImage image;
static FILE* file;
static int sock = -1;
static struct sockaddr_in to_pc;
static char text[1024];
static volatile int quit, closed;

static void note(int show, const char* fmt, ...)
{
    char s[600];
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

// The scene with n SPUs, the changed pixels to a picture that holds the scene already. The milliseconds for a picture.
static double run(void* to, u32 to_pitch, int n, int threshold, char* parts, size_t size)
{
    sysSpuThreadGroupAttribute group_attr = { 0 };
    sys_spu_group_t group;
    sys_spu_thread_t thread;
    u32 cause, status, slowest = 0;
    Job sum = { 0 };
    double scale;
    int i, k;
    s32 r;

    memset(shared, 0, sizeof(shared));
    sysSpuThreadGroupAttributeInitialize(group_attr);
    sysSpuThreadGroupAttributeName(group_attr, "aa");
    r = sysSpuThreadGroupCreate(&group, n, 100, &group_attr);
    for (i = 0; i < n && r == 0; i++) {
        sysSpuThreadAttribute attr = { 0 };
        sysSpuThreadArgument arg = { 0 };

        jobs[i] = (Job) { (u32) (uintptr_t) scene, (u32) (uintptr_t) to, (u32) (uintptr_t) (rows + BLOCK),
                          (u32) (uintptr_t) (columns + 2 * BLOCK), (u32) (uintptr_t) shared, to_pitch, threshold, REPEATS };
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
        sum.edges += jobs[i].edges;
        sum.tiles += jobs[i].tiles;
        sum.wait += jobs[i].wait;
        sum.read += jobs[i].read;
        sum.written += jobs[i].written;
        sum.runs += jobs[i].runs;
        sum.blended += jobs[i].blended;
        for (k = 0; k < 5; k++) {
            sum.parts[k] += jobs[i].parts[k];
        }
    }
    scale = milliseconds(1000000) / 1000000 / REPEATS;
    snprintf(parts, size, "work of all: edges %.2f ms, tiles %.2f ms, DMA waits in them %.2f ms; tiles read %u of %u, written %u KB, runs %u, vectors %u; rows %.2f, columns %.2f, turning %.2f, reading %.2f, blending %.2f",
             sum.edges * scale, sum.tiles * scale, sum.wait * scale, sum.read, ACROSS * DOWN, sum.written / 4, sum.runs, sum.blended,
             sum.parts[0] * scale, sum.parts[1] * scale, sum.parts[2] * scale, sum.parts[3] * scale, sum.parts[4] * scale);
    return slowest * scale;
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

// A picture drawn as a texture on a quad.
static void draw_copy(u8 to_location, u32 to, u32 to_pitch, u8 format, u32 from, u32 from_pitch, u32 width, u32 height)
{
    static const f32 corners[4][2] = { { -1, 1 }, { 1, 1 }, { 1, -1 }, { -1, -1 } };
    static u32 fp_offset;
    const f32 scale[4] = { width / 2.0f, height / -2.0f, 0.5f, 0 }, offset[4] = { width / 2.0f, height / 2.0f, 0.5f, 0 };
    const rsxVertexProgram* vp = (const rsxVertexProgram*) quad_vpo;
    const rsxFragmentProgram* fp = (const rsxFragmentProgram*) quad_fpo;
    gcmSurface sf = { 0 };
    gcmTexture t = { 0 };
    void* ucode;
    u32 size, i;

    if (fp_offset == 0) {
        void* p;

        rsxFragmentProgramGetUCode(fp, &ucode, &size);
        p = rsxMemalign(64, size);
        memcpy(p, ucode, size);
        rsxAddressToOffset(p, &fp_offset);
    }
    sf.colorFormat = format;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = to_location;
    sf.colorOffset[0] = to;
    sf.colorPitch[0] = to_pitch;
    for (i = 1; i < 4; i++) {
        sf.colorLocation[i] = GCM_LOCATION_RSX;
        sf.colorPitch[i] = 64;
    }
    sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthPitch = PITCH;
    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width = width;
    sf.height = height;
    rsxSetSurface(context, &sf);
    rsxSetViewport(context, 0, 0, width, height, 0.0f, 1.0f, scale, offset);
    rsxSetScissor(context, 0, 0, width, height);
    for (i = 0; i < 8; i++) {
        rsxSetViewportClip(context, i, width, height);
    }
    rsxSetDepthTestEnable(context, GCM_FALSE);
    rsxSetDepthWriteEnable(context, GCM_FALSE);
    rsxSetCullFaceEnable(context, GCM_FALSE);
    rsxSetColorMask(context, GCM_COLOR_MASK_B | GCM_COLOR_MASK_G | GCM_COLOR_MASK_R | GCM_COLOR_MASK_A);
    t.format = GCM_TEXTURE_FORMAT_A8R8G8B8 | GCM_TEXTURE_FORMAT_LIN;
    t.mipmap = 1;
    t.dimension = GCM_TEXTURE_DIMS_2D;
    t.cubemap = GCM_FALSE;
    t.remap = 0xAAE4;
    t.width = width;
    t.height = height;
    t.depth = 1;
    t.location = GCM_LOCATION_RSX;
    t.pitch = from_pitch;
    t.offset = from;
    rsxInvalidateTextureCache(context, GCM_INVALIDATE_TEXTURE);
    rsxLoadTexture(context, 0, &t);
    rsxTextureControl(context, 0, GCM_TRUE, 0, 12 << 8, GCM_TEXTURE_MAX_ANISO_1);
    rsxTextureFilter(context, 0, 0, GCM_TEXTURE_NEAREST, GCM_TEXTURE_NEAREST, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
    rsxTextureWrapMode(context, 0, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, 0,
                       GCM_TEXTURE_ZFUNC_LESS, 0);
    rsxVertexProgramGetUCode(vp, &ucode, &size);
    rsxLoadVertexProgram(context, vp, ucode);
    rsxLoadFragmentProgramLocation(context, fp, fp_offset, GCM_LOCATION_RSX);
    rsxDrawVertexBegin(context, GCM_TYPE_QUADS);
    for (i = 0; i < 4; i++) {
        const f32 place[2] = { corners[i][0] * 0.5f + 0.5f, 0.5f - corners[i][1] * 0.5f };
        const f32 position[4] = { corners[i][0], corners[i][1], 0.5f, 1.0f };

        rsxDrawVertex2f(context, rsxVertexProgramGetAttribIndex(vp, "place"), place);
        rsxDrawVertex4f(context, rsxVertexProgramGetAttribIndex(vp, "position"), position);
    }
    rsxDrawVertexEnd(context);
}

// The ways for the RSX to copy a picture from local memory to main memory.
enum { COPIED, LONG_LINES, BLITTED, DRAWN, TILED, TILED_DRAWN, BYTES, SCENE, SCENE_AND_COPY, WAYS };
enum { TILE_PITCH = 8192, TILE_SIZE = TILE_PITCH * 1088 };
static const char* const ways[WAYS] = { "plain copy", "copied in lines of 2 MB", "blitted", "drawn", "copied from a tiled region",
                                        "drawn from a tiled region", "drawn as one byte a pixel", "(4 pictures drawn in video memory)",
                                        "(those and a plain copy)" };

static void copy(int way, u32 to)
{
    int i;

    switch (way) {
    case LONG_LINES:
        for (i = 0; i < SIZE; i += 2 << 20) {
            rsxSetTransferData(context, GCM_TRANSFER_LOCAL_TO_MAIN, to + i, 2 << 20, local + i, 2 << 20,
                               SIZE - i < 2 << 20 ? SIZE - i : 2 << 20, 1);
        }
        break;
    case BLITTED:
        rsxSetTransferImage(context, GCM_TRANSFER_LOCAL_TO_MAIN, to, PITCH, 0, 0, local, PITCH, 0, 0,
                            WIDTH, HEIGHT, 4);
        break;
    case DRAWN:
        draw_copy(GCM_LOCATION_CELL, to, PITCH, GCM_SURFACE_X8R8G8B8, local, PITCH, WIDTH, HEIGHT);
        break;
    case TILED:
        rsxSetTransferData(context, GCM_TRANSFER_LOCAL_TO_MAIN, to, PITCH, tiled, TILE_PITCH, PITCH, HEIGHT);
        break;
    case TILED_DRAWN:
        draw_copy(GCM_LOCATION_CELL, to, PITCH, GCM_SURFACE_X8R8G8B8, tiled, TILE_PITCH, WIDTH, HEIGHT);
        break;
    case BYTES:
        draw_copy(GCM_LOCATION_CELL, to, WIDTH, GCM_SURFACE_B8, local, PITCH, WIDTH, HEIGHT);
        break;
    case SCENE:
    case SCENE_AND_COPY:
        // Does the copy go on beside drawing?
        for (i = 0; i < 4; i++) {
            draw_copy(GCM_LOCATION_RSX, offsets[0], screen.width * 4, GCM_SURFACE_X8R8G8B8, local, PITCH, screen.width < WIDTH ? screen.width : WIDTH, screen.height);
        }
        if (way == SCENE) {
            break;
        }
        // Fall through.
    default:
        rsxSetTransferData(context, GCM_TRANSFER_LOCAL_TO_MAIN, to, PITCH, local, PITCH, PITCH, HEIGHT);
    }
}

static void time_copies(void)
{
    const volatile gcmReportData* r = gcmGetReportDataAddress(0);
    u32 to;
    int way, i, differ;

    rsxAddressToOffset(copied, &to);
    for (way = 0; way < WAYS; way++) {
        memset(copied, 0, SIZE);
        finish();
        rsxSetTimeStamp(context, 0);
        for (i = 0; i < REPEATS; i++) {
            copy(way, to);
        }
        rsxSetWaitForIdle(context);
        rsxSetTimeStamp(context, 1);
        finish();
        for (i = 0, differ = 0; i < WIDTH * HEIGHT; i++) {
            differ += ((copied[i] ^ scene[i]) & 0xFFFFFF) != 0;
        }
        note(0, "aa: RSX to main memory, %s: %.2f ms, %d pixels differ", ways[way], (r[1].timer - r[0].timer) / 1e6 / REPEATS, differ);
    }
}

// Every dx-th pixel of every dy-th line, as the game's depth reads need them: whole lines, or a blit that takes only those.
static void time_points(const char* name, u32 from, u32 pitch, const u32* want, u32 want_pitch, u32 width, u32 dx, u32 dy, u32 h)
{
    const volatile gcmReportData* r = gcmGetReportDataAddress(0);
    const u32 w = width / dx, part = width > 1920 ? 1920 / dx : w;
    u32 to, x, y, n, differ[2] = { 0 }, at[2] = { 0 };
    double ms[2];
    int way, i;

    rsxAddressToOffset(copied, &to);
    for (way = 0; way < 2; way++) {
        memset(copied, 0, SIZE);
        finish();
        rsxSetTimeStamp(context, 0);
        for (i = 0; i < REPEATS; i++) {
            if (way == 0) {
                rsxSetTransferData(context, GCM_TRANSFER_LOCAL_TO_MAIN, to, width * 4, from, pitch * dy, width * 4, h);
                continue;
            }
            rsxSetTransferScaleMode(context, GCM_TRANSFER_LOCAL_TO_MAIN, GCM_TRANSFER_SURFACE);
            for (x = 0; x < w; x += part) {
                gcmTransferSurface surface = { .format = GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8, .pitch = w * 4, .offset = to };
                gcmTransferScale s = {
                    .conversion = GCM_TRANSFER_CONVERSION_TRUNCATE, .format = GCM_TRANSFER_SCALE_FORMAT_A8R8G8B8,
                    .operation = GCM_TRANSFER_OPERATION_SRCCOPY, .clipX = x, .clipW = part, .clipH = h, .outX = x, .outW = part,
                    .outH = h, .ratioX = dx << 20, .ratioY = dy << 20, .inW = part * dx, .inH = h * dy, .pitch = pitch,
                    .origin = GCM_TRANSFER_ORIGIN_CORNER, .interp = GCM_TRANSFER_INTERPOLATOR_NEAREST, .offset = from + x * dx * 4,
                };

                rsxSetTransferScaleSurface(context, &s, &surface);
            }
        }
        rsxSetWaitForIdle(context);
        rsxSetTimeStamp(context, 1);
        finish();
        ms[way] = (r[1].timer - r[0].timer) / 1e6 / REPEATS;
        // Which pixel of each dx x dy the blit takes is not documented: the one that fits best.
        differ[way] = ~0u;
        for (i = 0; i < (way == 0 ? 1 : dx * dy); i++) {
            for (y = 0, n = 0; y < h; y++) {
                for (x = 0; x < w; x++) {
                    n += (way == 0 ? copied[y * width + x * dx] : copied[y * w + x]) !=
                         want[(y * dy + i / dx) * (want_pitch / 4) + x * dx + i % dx];
                }
            }
            if (n < differ[way]) {
                differ[way] = n;
                at[0] = i % dx;
                at[1] = i / dx;
            }
        }
    }
    note(1, "%s: lines %.2f ms, %u wrong; points %.2f ms, %u wrong, pixel %u of line %u", name, ms[0], differ[0], ms[1], differ[1],
         at[0], at[1]);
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
    tiled_picture = rsxMemalign(65536, TILE_SIZE);
    rsxAddressToOffset(tiled_picture, &tiled);
    i = gcmSetTileInfo(0, GCM_LOCATION_RSX, tiled, TILE_SIZE, TILE_PITCH, GCM_COMPMODE_DISABLED, 0, 0);
    i = i != 0 ? i : gcmBindTile(0);
    if (i != 0) {
        note(1, "No tiled region: %08x", i);
    }
}

// The scene to where the SPUs' changes go on top.
static void hand_over(int mode, u32 to, u32 pitch)
{
    u32 a;

    rsxAddressToOffset(scene, &a);
    rsxSetTransferData(context, mode, to, pitch, a, PITCH, PITCH, HEIGHT);
    finish();
}

static void measure(const char* name)
{
    char parts[512];
    int n, i, differ;
    u32 sum;
    double ms;
    u32 to;

    rsxAddressToOffset(done, &to);
    hand_over(GCM_TRANSFER_MAIN_TO_MAIN, to, PITCH);
    ms = run(done, PITCH, 1, NEVER, parts, sizeof(parts));
    note(0, "aa: %s, 1 SPU, no edges: %.2f ms; %s", name, ms, parts);
    for (n = 1; n <= MOST; n++) {
        ms = run(done, PITCH, n, 24, parts, sizeof(parts));
        note(n != 2 && n != 4, "%s, %d SPU%s: %.1f ms", name, n, n > 1 ? "s" : "", ms);
        note(0, "aa: %.2f ms; %s", ms, parts);
        sysUtilCheckCallback();
    }
    // To see that another way to do the same gives the same picture.
    for (i = 0, sum = 0; i < WIDTH * HEIGHT; i++) {
        sum = (sum << 5 | sum >> 27) + (done[i] & 0xFFFFFF);
    }
    note(0, "aa: %s, the sum of the result: %08x", name, sum);
    // Where the game draws: is a tiled region in order for the SPUs too?
    hand_over(GCM_TRANSFER_MAIN_TO_LOCAL, tiled, TILE_PITCH);
    ms = run(tiled_picture, TILE_PITCH, 3, 24, parts, sizeof(parts));
    rsxAddressToOffset(copied, &to);
    memset(copied, 0, SIZE);
    copy(TILED, to);
    rsxSetWaitForIdle(context);
    finish();
    for (i = 0, differ = 0; i < WIDTH * HEIGHT; i++) {
        differ += ((copied[i] ^ done[i]) & 0xFFFFFF) != 0;
    }
    note(0, "aa: 3 SPUs, to a tiled region: %.2f ms, %d pixels differ; %s", ms, differ, parts);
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
    copied = (u32*) ((char*) scene + (10 << 20));
    done = (u32*) ((char*) copied + (10 << 20));
    rows = memalign(128, ROWS_SIZE);
    columns = memalign(128, COLUMNS_SIZE);
    memset(rows, 0, ROWS_SIZE);
    memset(columns, 0, COLUMNS_SIZE);
    note(0, "aa: test of antialiasing on SPUs, 1920x1080, %d pictures each", REPEATS);

    draw_scene(300, 0);
    hand_over(GCM_TRANSFER_MAIN_TO_LOCAL, local, PITCH);
    hand_over(GCM_TRANSFER_MAIN_TO_LOCAL, tiled, TILE_PITCH);
    time_copies();
    time_points("depths of 1920x1080", local, PITCH, scene, PITCH, 1920, 3, 8, 135);
    time_points("with two samples", local, 2 * PITCH, scene, 2 * PITCH, 3840, 6, 8, 67);
    time_points("from tiled memory", tiled, TILE_PITCH, scene, PITCH, 1920, 3, 8, 135);

    r = sysSpuInitialize(6, 0);
    r = sysSpuImageImport(&image, aa_spu_elf, SPU_IMAGE_PROTECT);
    if (r != 0) {
        note(1, "The SPU program was not loaded: %08x", (u32) r);
    }
    draw_scene(1500, 60);
    measure("Hard scene");
    draw_scene(300, 0);
    measure("Like a race");
    // A picture of the game, if there is one beside the program: 1920x1080, X8R8G8B8.
    snprintf(path, sizeof(path), "%s", argc > 0 && argv != NULL ? argv[0] : "");
#ifdef RETURN_TO
    strcpy(path, "/dev_hdd0/tmp/");
#endif
    if (strrchr(path, '/') != NULL) {
        strcpy(strrchr(path, '/') + 1, "in.raw");
        f = fopen(path, "rb");
        if (f != NULL && fread(scene, 1, SIZE, f) == SIZE) {
            measure("Game");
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
#ifdef RETURN_TO
    // Sent with ps3load: back to the loader, for the next one.
    finish();
    sysProcessExitSpawn2(RETURN_TO, NULL, NULL, NULL, 0, 1001, SYS_PROCESS_SPAWN_STACK_SIZE_1M);
#endif
    msgDialogOpen2(MSG_DIALOG_NORMAL | MSG_DIALOG_BTN_TYPE_OK, text, on_dialog, NULL, NULL);
    for (in = 0; !quit; in++) {
        show(in / 120 % 2 ? done : scene);
        sysUtilCheckCallback();
    }
    msgDialogAbort();
    finish();
    return 0;
}
