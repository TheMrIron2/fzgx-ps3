/* Tests the PSL1GHT patches of the folder above, and newlib's setjmp, on a PS3. The old and the patched functions are both
   linked in, as old_ and new_. A system dialog shows the results, and /dev_hdd0/tmp/psl1ght-tests.txt has the details.
   "old" lines should say that the fault is there: a test that finds nothing wrong with the old code proves nothing. */
#include <errno.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <net/net.h>
#include <netinet/in.h>
#include <ppu-asm.h>
#include <rsx/rsx.h>
#include <sys/socket.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/msg.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>
#include <usb/usb.h>

extern const u8 test_fpo[], test_vpo[];

#define WIDTH 256
#define HEIGHT 64
#define LABEL 100

void old_constants(gcmContextData *context, u32 start, u32 count, const f32 *data);
void new_constants(gcmContextData *context, u32 start, u32 count, const f32 *data);
void old_setup(gcmContextData *context, const u32 *addr, u32 size, gcmContextCallback cb);
void new_setup(gcmContextData *context, const u32 *addr, u32 size, gcmContextCallback cb);
void old_user_callback(gcmContextCallback cb);
void new_user_callback(gcmContextCallback cb);
void old_current_buffer(gcmContextData **context, const u32 *addr, u32 size);
void new_current_buffer(gcmContextData **context, const u32 *addr, u32 size);
void new_line_width(gcmContextData *context, f32 width);
int old_setjmp(void *buf), new_setjmp(void *buf);
void old_longjmp(void *buf, int value), new_longjmp(void *buf, int value);
int regs_test(void *set, void *jump, void *buf, const void *in, void *out);

static char text[512];
static FILE *report;
static u32 failed, count;
static volatile int closed, quit;
static gcmContextData *context;
static u32 *buffers[2], *target, target_offset, frame, sync_value;
static videoResolution screen;
static const rsxVertexProgram *vp = (const rsxVertexProgram *) test_vpo;
static const rsxFragmentProgram *fp = (const rsxFragmentProgram *) test_fpo;
static void *vp_ucode;
static u32 fp_offset;
static rsxProgramConst *scale_const, *colour_const;
static u32 pos_attr, value_attr;
static char *vertices;
static u32 used;

static void detail(const char *fmt, ...)
{
    char line[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    if (report != NULL) {
        fprintf(report, "%s\n", line);
        fflush(report); /* the last line shows where a crash was */
    }
}

static void result(const char *name, int ok)
{
    size_t length = strlen(text);

    count++;
    failed += !ok;
    snprintf(text + length, sizeof(text) - length, "%s %s\n", ok ? "PASS" : "FAIL", name);
    detail("%s %s", ok ? "PASS" : "FAIL", name);
}

static void note(const char *fmt, ...)
{
    size_t length = strlen(text);
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text + length, sizeof(text) - length, fmt, ap);
    va_end(ap);
    detail("%s", text + length);
    length = strlen(text);
    snprintf(text + length, sizeof(text) - length, "\n");
}

/* ---- setjmp ---- */

static u32 jump_errors(void *set, void *jump, const char *name)
{
    static u64 in[60] __attribute__((aligned(16))), out[60] __attribute__((aligned(16)));
    static u64 buf[72] __attribute__((aligned(16)));
    u32 i, wrong = 0;
    int value;

    for (i = 0; i < 60; i++) {
        in[i] = 0x4123456700000000ull + 0x0001000100010001ull * (i + 1);
        out[i] = 0;
    }
    value = regs_test(set, jump, buf, in, out);
    for (i = 0; i < 60; i++) {
        if (i != 17 && in[i] != out[i]) {
            if (wrong++ == 0) {
                detail("  %s: value %u was %016llx, is %016llx", name, i, in[i], out[i]);
            }
        }
    }
    detail("  %s: result %d, %u of 59 values wrong", name, value, wrong);
    return value == 7 ? wrong : 100;
}

/* ---- command buffers ---- */

static u32 calls;
static u32 small[256] __attribute__((aligned(64)));

static s32 on_full(gcmContextData *full, u32 needed)
{
    calls++;
    full->current = full->begin;
    return 0;
}

static void test_buffers(void)
{
    gcmContextData ctx;
    gcmContextData *user = NULL;
    u32 want = (u32) (u64) small + sizeof(small) - 4, end, i, *stored;

    old_setup(&ctx, small, sizeof(small), on_full);
    end = (u32) ctx.end;
    detail("  old end %08x, should be %08x", end, want);
    result("3 old buffer end is wrong", end != want);
    new_setup(&ctx, small, sizeof(small), on_full);
    for (i = 0, calls = 0; i < 1000; i++) {
        rsxSetPointSize(&ctx, 1.0f);
    }
    detail("  new end %08x, %u callbacks for 2000 words", (u32) ctx.end, calls);
    result("3 new buffer end", (u32) ctx.end == want && calls == 7);

    old_current_buffer(&user, small, sizeof(small));
    old_user_callback(on_full);
    stored = (u32 *) (u64) (u32) user->callback;
    /* rsxContextCallback would jump to the first word. */
    detail("  old callback %p: %08x %08x", stored, stored[0], stored[1]);
    result("4 old callback is unusable", stored[0] == 0);
    new_current_buffer(&user, small, sizeof(small));
    new_user_callback(on_full);
    stored = (u32 *) (u64) (u32) user->callback;
    detail("  new callback %p: %08x %08x", stored, stored[0], stored[1]);
    for (i = 0, calls = 0; stored[0] != 0 && i < 1000; i++) {
        rsxSetPointSize(user, 1.0f);
    }
    result("4 new callback", calls == 7);
}

/* ---- drawing ---- */

static void finish(void)
{
    u32 waited;

    rsxSetWriteBackendLabel(context, LABEL, ++sync_value);
    rsxFlushBuffer(context);
    for (waited = 0; *(vu32 *) gcmGetLabelAddress(LABEL) != sync_value; waited++) {
        usleep(100);
        if (waited == 30000) {
            detail("the RSX stopped");
            waited = 0;
            result("the RSX stopped", 0);
            fclose(report);
            _exit(1);
        }
    }
}

static void bind_target(void)
{
    gcmSurface sf;
    f32 scale[4] = { WIDTH / 2, HEIGHT / -2, 0.5f, 0.0f }, offset[4] = { WIDTH / 2, HEIGHT / 2, 0.5f, 0.0f };
    u32 i;

    memset(&sf, 0, sizeof(sf));
    sf.colorFormat = GCM_SURFACE_A8R8G8B8;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorOffset[0] = target_offset;
    sf.colorPitch[0] = WIDTH * 4;
    sf.colorPitch[1] = sf.colorPitch[2] = sf.colorPitch[3] = 64;
    sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthOffset = target_offset + WIDTH * HEIGHT * 4;
    sf.depthPitch = WIDTH * 4;
    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width = WIDTH;
    sf.height = HEIGHT;
    rsxSetSurface(context, &sf);
    rsxSetViewport(context, 0, 0, WIDTH, HEIGHT, 0.0f, 1.0f, scale, offset);
    rsxSetScissor(context, 0, 0, WIDTH, HEIGHT);
    for (i = 0; i < 8; i++) {
        rsxSetViewportClip(context, i, WIDTH, HEIGHT);
    }
}

static void bind_state(void)
{
    rsxSetColorMask(context, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    rsxSetColorMaskMrt(context, 0);
    rsxSetDepthTestEnable(context, GCM_FALSE);
    rsxSetDepthWriteEnable(context, GCM_FALSE);
    rsxSetBlendEnable(context, GCM_FALSE);
    rsxSetCullFaceEnable(context, GCM_FALSE);
    rsxSetShadeModel(context, GCM_SHADE_MODEL_SMOOTH);
    rsxSetUserClipPlaneControl(context, 0, 0, 0, 0, 0, 0);
}

static void bind_vertex_program(void)
{
    static const f32 zero[4];

    rsxLoadVertexProgram(context, vp, vp_ucode);
    rsxSetVertexProgramParameter(context, vp, scale_const, zero);
}

static void bind_fragment_program(void)
{
    rsxLoadFragmentProgramLocation(context, fp, fp_offset, GCM_LOCATION_RSX);
}

static void set_colour(const f32 *colour)
{
    rsxSetVertexProgramParameter(context, vp, colour_const, colour);
}

/* The next vertices: positions in pixels, and one value of 4 components for all of them. */
static void bind_vertices(const f32 (*at)[2], u32 n, const void *value, u32 size, u32 components, u8 type)
{
    f32 *pos = (f32 *) (vertices + used);
    char *values = vertices + used + n * 12;
    u32 i, offset;

    for (i = 0; i < n; i++) {
        pos[i * 3] = at[i][0] * 2 / WIDTH - 1;
        pos[i * 3 + 1] = 1 - at[i][1] * 2 / HEIGHT;
        pos[i * 3 + 2] = 0;
        memcpy(values + i * 16, value, size);
    }
    used += (n * 28 + 127) & ~127;
    rsxAddressToOffset(pos, &offset);
    rsxBindVertexArrayAttrib(context, pos_attr, 0, offset, 12, 3, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxAddressToOffset(values, &offset);
    rsxBindVertexArrayAttrib(context, value_attr, 0, offset, 16, components, type, GCM_LOCATION_RSX);
    rsxInvalidateVertexCache(context);
}

/* The target has 16 tiles of 16 pixels; a test draws the top half of one. */
static void bind_tile(u32 tile, const void *value, u32 size, u32 components, u8 type)
{
    f32 x = tile * 16;
    f32 at[4][2] = { { x, 0 }, { x + 16, 0 }, { x + 16, 32 }, { x, 32 } };

    bind_vertices((const f32(*)[2]) at, 4, value, size, components, type);
}

static void draw_tile(void)
{
    rsxDrawVertexArray(context, GCM_TYPE_QUADS, 0, 4);
}

static u32 tile_colour(u32 tile)
{
    return ((vu32 *) target)[16 * WIDTH + tile * 16 + 8];
}

static void clear(void)
{
    used = 0;
    bind_target();
    bind_state();
    rsxSetClearColor(context, 0);
    rsxClearSurface(context, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
    bind_vertex_program();
    bind_fragment_program();
}

static int near_colour(u32 got, u32 want)
{
    int i;

    for (i = 0; i < 32; i += 8) {
        int d = (int) (got >> i & 255) - (int) (want >> i & 255);

        if (d < -2 || d > 2) {
            return 0;
        }
    }
    return 1;
}

static u32 argb(const f32 *c)
{
    return (u32) (c[3] * 255 + 0.5f) << 24 | (u32) (c[0] * 255 + 0.5f) << 16 | (u32) (c[1] * 255 + 0.5f) << 8 |
           (u32) (c[2] * 255 + 0.5f);
}

/* Writes the load to memory first. The old code leaves gaps in the stream, and zeros there are commands that do nothing;
   with old data in them the RSX could stop. */
static void load_constants(void (*load)(gcmContextData *, u32, u32, const f32 *), u32 start, u32 size, const f32 *data)
{
    static u32 words[2048];
    gcmContextData ctx;
    u32 used_words;

    memset(words, 0, sizeof(words));
    new_setup(&ctx, words, sizeof(words), NULL);
    load(&ctx, start, size, data);
    used_words = ctx.current - ctx.begin;
    rsxSetNopCommand(context, used_words); /* makes room */
    memcpy(context->current - used_words, words, used_words * 4);
}

/* Loads size floats so that each of 16 places in turn is the colour's register, and compares the 16 tiles. */
static u32 constant_errors(void (*load)(gcmContextData *, u32, u32, const f32 *), u32 size, const char *name)
{
    static const f32 zero[4];
    static f32 data[512];
    u32 vectors = size / 4, wrong = 0, i, tile;

    for (i = 0; i < 512; i++) {
        data[i] = (f32) (1 + i * 37 % 200) / 255.0f;
    }
    clear();
    for (tile = 0; tile < 16; tile++) {
        u32 k = tile % vectors;

        bind_tile(tile, zero, 16, 4, GCM_VERTEX_DATA_TYPE_F32);
        load_constants(load, colour_const->index - k, size, data);
        bind_vertex_program(); /* its own constants, which the load may have overwritten */
        /* The program reads its colour from the register that got vector k. */
        draw_tile();
    }
    finish();
    for (tile = 0; tile < 16; tile++) {
        u32 want = argb(data + tile % vectors * 4), got = tile_colour(tile);

        if (!near_colour(got, want)) {
            if (wrong++ == 0) {
                detail("  %s, %u floats: vector %u gave %08x, should be %08x", name, size, tile % vectors, got, want);
            }
        }
    }
    detail("  %s, %u floats: %u of 16 wrong", name, size, wrong);
    return wrong;
}

static void test_constants(void)
{
    static const u32 sizes[] = { 4, 8, 28, 32, 64, 132, 512 };
    u32 i, bad_old = 0, bad_new = 0;

    detail("  the colour is in constant register %u", colour_const->index);
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        bad_old += constant_errors(old_constants, sizes[i], "old") != 0;
        bad_new += constant_errors(new_constants, sizes[i], "new") != 0;
    }
    detail("  sizes with an error: old %u, new %u of %u", bad_old, bad_new, i);
    result("1 old constants are wrong", bad_old == i);
    result("1 new constants", bad_new == 0);
}

static void test_types(void)
{
    static const f32 zero[4];
    static const struct {
        const char *name;
        u8 type, components, size;
        union {
            s16 s[4];
            u16 h[4];
            f32 f[4];
            u8 b[4];
            u32 w;
        } value;
        f32 scale;
        u32 want;
    } types[] = {
        { "1 S16_NORM", 1, 4, 8, { .s = { 32767, 16384, 8192, 32767 } }, 1.0f, 0xffff8040 },
        { "2 F32", 2, 4, 16, { .f = { 1.0f, 0.5f, 0.25f, 1.0f } }, 1.0f, 0xffff8040 },
        { "3 F16", 3, 4, 8, { .h = { 0x3c00, 0x3800, 0x3400, 0x3c00 } }, 1.0f, 0xffff8040 },
        { "4 U8", 4, 4, 4, { .b = { 255, 128, 64, 255 } }, 1.0f, 0xffff8040 },
        { "5 S16", 5, 4, 8, { .s = { 1000, 502, 251, 1000 } }, 0.001f, 0xffff8040 },
        { "6 S11_S11_S10_NORM", 6, 1, 4, { .w = 128u << 22 | 512u << 11 | 1023u }, 1.0f, 0xffff8040 },
        { "7 U8_INT", 7, 4, 4, { .b = { 200, 100, 50, 200 } }, 0.005f, 0xffff8040 },
    };
    u32 i, n = sizeof(types) / sizeof(types[0]), good = 0;

    clear();
    set_colour(zero);
    for (i = 0; i < n; i++) {
        f32 scale[4] = { types[i].scale, types[i].scale, types[i].scale, types[i].scale };

        rsxSetVertexProgramParameter(context, vp, scale_const, scale);
        bind_tile(i, &types[i].value, types[i].size, types[i].components, types[i].type);
        draw_tile();
    }
    finish();
    for (i = 0; i < n; i++) {
        int ok = near_colour(tile_colour(i), types[i].want);

        detail("  type %s: %08x, should be %08x%s", types[i].name, tile_colour(i), types[i].want, ok ? "" : ": WRONG");
        good += ok;
    }
    result("8 vertex data types", good == n);
}

static void test_line_width(void)
{
    static const f32 zero[4], white[4] = { 1, 1, 1, 1 }, widths[] = { 1, 1, 2, 4, 8, 16, 32 };
    u32 i, y, n = sizeof(widths) / sizeof(widths[0]), good = 0;

    clear();
    set_colour(white);
    for (i = 0; i < n; i++) {
        f32 at[2][2] = { { i * 16 + 2, 32.25f }, { i * 16 + 14, 32.25f } };

        bind_vertices((const f32(*)[2]) at, 2, zero, 16, 4, GCM_VERTEX_DATA_TYPE_F32);
        new_line_width(context, widths[i]);
        rsxDrawVertexArray(context, GCM_TYPE_LINES, 0, 2);
    }
    new_line_width(context, 1.0f);
    finish();
    for (i = 0; i < n; i++) {
        u32 lit = 0;

        for (y = 0; y < HEIGHT; y++) {
            lit += ((vu32 *) target)[y * WIDTH + i * 16 + 8] != 0;
        }
        detail("  width %.1f: %u pixels", widths[i], lit);
        if (i == 0) {
            continue; /* RPCS3 loses the first line after a clear, of any width: only in the details */
        }
        good += lit > 0 && lit + 1 >= (u32) widths[i] && lit <= (u32) widths[i] + 1;
    }
    result("7 new line width", good == n - 1);
}

/* ---- questions without a known answer ---- */

static void flip(void)
{
    gcmResetFlipStatus();
    gcmSetFlip(context, ++frame & 1);
    rsxFlushBuffer(context);
    gcmSetWaitFlip(context);
}

enum { TARGET = 1, STATE = 2, VERTEX = 4, FRAGMENT = 8, ATTRIBUTES = 16, ALL = 31 };

static void bind_groups(u32 groups, u32 tile, const f32 *colour)
{
    static const f32 zero[4];

    if (groups & TARGET) {
        bind_target();
    }
    if (groups & STATE) {
        bind_state();
    }
    if (groups & VERTEX) {
        bind_vertex_program();
        set_colour(colour);
    }
    if (groups & FRAGMENT) {
        bind_fragment_program();
    }
    if (groups & ATTRIBUTES) {
        bind_tile(tile, zero, 16, 4, GCM_VERTEX_DATA_TYPE_F32);
    }
}

/* Draws after a flip, with only some groups of state bound again. */
static void test_flip(void)
{
    static const struct {
        const char *name, *shown; /* in the details, and in the dialog if the draw is there */
        u32 groups;
    } cases[] = {
        { "no flip", NULL, 0 },
        { "nothing", "nothing", 0 },
        { "target", "target", TARGET },
        { "state", "state", STATE },
        { "vertex program", "VP", VERTEX },
        { "fragment program", "FP", FRAGMENT },
        { "attributes", "attr", ATTRIBUTES },
        { "all but target", "-target", ALL & ~TARGET },
        { "all but state", "-state", ALL & ~STATE },
        { "all but vertex program", "-VP", ALL & ~VERTEX },
        { "all but fragment program", "-FP", ALL & ~FRAGMENT },
        { "all but attributes", "-attr", ALL & ~ATTRIBUTES },
        { "all", "all", ALL },
    };
    static const f32 colour[4] = { 0.2f, 0.4f, 0.6f, 0.8f };
    char drawn[128] = "";
    u32 i, n = sizeof(cases) / sizeof(cases[0]);

    clear();
    for (i = 0; i < n; i++) {
        bind_groups(ALL, i, colour);
        if (i != 0) {
            flip();
        }
        bind_groups(cases[i].groups, i, colour);
        draw_tile();
    }
    finish();
    for (i = 0; i < n; i++) {
        int ok = near_colour(tile_colour(i), argb(colour));

        detail("  after a flip, bound again: %s: %08x, %s", cases[i].name, tile_colour(i), ok ? "drawn" : "LOST");
        if (ok && cases[i].shown != NULL) {
            snprintf(drawn + strlen(drawn), sizeof(drawn) - strlen(drawn), " %s", cases[i].shown);
        }
    }
    note("10 drawn after a flip:%s", drawn);
}

static void test_sendto(void)
{
    struct sockaddr_in to;
    int s, i, sent[2], error[2];

    sysModuleLoad(SYSMODULE_NET);
    i = netInitialize();
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    detail("  netInitialize %d, socket %d", i, s);
    for (i = 0; i < 2; i++) {
        memset(&to, 0, sizeof(to));
        to.sin_len = i ? sizeof(to) : 0;
        to.sin_family = AF_INET;
        to.sin_port = htons(18195);
        to.sin_addr.s_addr = htonl(0x7f000001);
        errno = 0;
        sent[i] = sendto(s, "test", 4, 0, (struct sockaddr *) &to, sizeof(to));
        error[i] = sent[i] < 0 ? errno : 0;
        detail("  sendto with sin_len %u: %d, errno %d", to.sin_len, sent[i], error[i]);
    }
    if (s >= 0) {
        close(s);
    }
    note("9 sendto: sin_len 0: %d, 16: %d", sent[0], sent[1]);
}

typedef struct {
    u32 name, probe, attach, detach;
} LddOps;
s32 usbRegisterExtraLddEx(LddOps *ops, u16 vendor, u16 product);
s32 usbUnregisterExtraLddEx(LddOps *ops);

static s32 on_device(s32 device)
{
    return -1;
}

/* A library that keeps the pointer knows the driver by it, so an equal structure elsewhere does not unregister it. */
static void test_usb(void)
{
    static LddOps ops, copy;
    s32 init, reg, other, same;

    sysModuleLoad(SYSMODULE_USB);
    init = usbInit();
    ops.name = (u32) (u64) "psl1ght-test";
    ops.probe = ops.attach = ops.detach = (u32) (u64) __get_opd32(on_device);
    copy = ops;
    reg = usbRegisterExtraLddEx(&ops, 0x057e, 0x0337);
    other = usbUnregisterExtraLddEx(&copy);
    same = usbUnregisterExtraLddEx(&ops);
    detail("  usbInit %08x, register %08x, unregister with a copy %08x, with the original %08x", init, reg, other, same);
    note("5 usb keeps the pointer: %s", reg != 0 ? "register failed" : other != 0 && same == 0 ? "YES" : "no");
    usbEnd();
}

/* ---- screen ---- */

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
    void *ucode, *fp_memory;
    u32 i, offset, pitch, size;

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
        memset(buffers[i], 0, screen.height * pitch);
        rsxAddressToOffset(buffers[i], &offset);
        gcmSetDisplayBuffer(i, offset, pitch, screen.width, screen.height);
    }
    target = rsxMemalign(4096, WIDTH * HEIGHT * 8);
    rsxAddressToOffset(target, &target_offset);
    vertices = rsxMemalign(128, 1 << 20);
    rsxVertexProgramGetUCode(vp, &vp_ucode, &size);
    rsxFragmentProgramGetUCode(fp, &ucode, &size);
    fp_memory = rsxMemalign(64, size);
    memcpy(fp_memory, ucode, size);
    rsxAddressToOffset(fp_memory, &fp_offset);
    scale_const = rsxVertexProgramGetConst(vp, "scale");
    colour_const = rsxVertexProgramGetConst(vp, "colour");
    pos_attr = rsxVertexProgramGetAttribIndex(vp, "position");
    value_attr = rsxVertexProgramGetAttribIndex(vp, "value");
}

int main(void)
{
    u32 i, n, color;

    report = fopen("/dev_hdd0/tmp/psl1ght-tests.txt", "w");
    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_system, NULL);
    result("2 old setjmp loses bits", jump_errors(old_setjmp, old_longjmp, "old") != 0);
    result("2 new setjmp", jump_errors(new_setjmp, new_longjmp, "new") == 0);
    test_buffers();
    init_screen();
    test_constants();
    test_types();
    test_line_width();
    test_flip();
    test_sendto();
    test_usb();
    if (failed) {
        note("%u of %u FAILED", failed, count);
    } else {
        note("All %u passed", count);
    }
    if (report != NULL) {
        fclose(report);
        report = NULL;
    }

    color = failed ? 0x00600000 : 0x00006000;
    for (i = 0; i < 2; i++) {
        for (n = 0; n < (u32) screen.width * screen.height; n++) {
            buffers[i][n] = color;
        }
    }
    msgDialogOpen2(MSG_DIALOG_NORMAL | MSG_DIALOG_BTN_TYPE_OK, text, on_dialog, NULL, NULL);
    while (!closed && !quit) {
        sysUtilCheckCallback();
        flip();
        while (gcmGetFlipStatus() != 0 && !quit) {
            usleep(200);
            sysUtilCheckCallback();
        }
    }
    msgDialogAbort();
    finish();
    return 0;
}
