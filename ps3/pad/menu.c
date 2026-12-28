// The options' menu and the times in the corner. The game thread runs the menu; the GP thread draws both, as pictures that
// the presents show over the game (gx_rsx_set_screen). After melee-ps3's menu, in the look of the game's own: its
// windows and letters (art.h), at the size of the TV's pixels.
#include "menu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../gx/backend.h"
#include "../os/bench.h"
#include "../os/options.h"
#include "../os/prof.h"
#include "../os/sys.h"
#include "../os/udplog.h"
#include "art.h"

// Lengths in the pictures' own pixels, 540 of which are the screen's height: 2 x 2 of a 1920x1080 screen each.
#define UNITS 540
#define MENU_W 432
#define TIMES_W 120
#define TIMES_H 82
#define ROW_H 20
#define HELP_H 52
#define TEXT 12
#define VALUE_X 236
#define MAX_W 864
#define MAX_H 448 // of a page
// Presents between two readings of the times.
#define TIMES_EVERY 30
#define STICK_DIR 48
// Retraces that up or down is held until the choice goes on by itself, and from then on from row to row.
#define REPEAT_FIRST 18
#define REPEAT_NEXT 6

#define WHITE 0xFFFFFFFFu
#define COLOR_BACK 0xA0080A20u
#define COLOR_GLOW 0xFF3838C8u
#define COLOR_BAR 0x0010A8A8u
#define COLOR_LABEL 0xFF00F0FFu
#define COLOR_EDGE 0xFF1010A0u

enum { DIR_UP = 1, DIR_DOWN = 2, DIR_LEFT = 4, DIR_RIGHT = 8 };

static u32 menu_pixels[MAX_W * MAX_H] __attribute__((aligned(128)));
static u32 back_pixels[2][MAX_W * MAX_H]; // the pages without their texts
static u32 times_pixels[256 * 192] __attribute__((aligned(128)));
static u32 times_back[256 * 192]; // the times without their digits
static float unit; // pixels

// A page's rows: options, or another page. The menu has what a player can see or may want to choose. Ways of drawing that
// leave the picture as it is are always on; only the setting "options" turns them off, to measure them.
#define TO_GRAPHICS OPT_COUNT
#define BENCHMARK (OPT_COUNT + 1)
#define ARCADE (OPT_COUNT + 2)
static const struct {
    int n, rows[7];
} pages[2] = {
    { 5, { TO_GRAPHICS, OPT_BUTTONS, OPT_PERFORMANCE, BENCHMARK, ARCADE } },
    { 7, { OPT_RESOLUTION, OPT_ASPECT, OPT_SMOOTH, OPT_HUD, OPT_JETS, OPT_SHIMMER, OPT_SOME } },
};
_Static_assert((sizeof(pages[0].rows) / sizeof(int) * ROW_H + 24 + 4 + HELP_H) * (MAX_W / MENU_W) <= MAX_H, "a page of so many rows fits");
#define AT(page, row) ((page) << 8 | (row))
// The help of the rows that are not options.
static const char* const other_help[][2] = {
    { "The size and the shape of the picture,", "and how it is drawn." },
    { "Times a race on every course. It begins", "at the title or at the main menu." },
    { "The arcade game, which is on the disc.", "It begins at the title or at the main menu." },
    { "Leaves F-ZERO AX, also from a race,", "for the main menu of F-ZERO GX." },
};

static volatile bool open;
static volatile int at; // AT(page, row), one value for both threads
// Changes with the menu's picture; the GP thread draws it again when it differs from drawn.
static volatile u32 serial = 1;
static u32 drawn;
static u16 held;
static u8 dirs;
// The buttons that closed the menu: the game sees them only once they were up. Others that are held go on.
static u16 closing;
static bool changed;

// In units.
static Box box(float x, float y, float w, float h)
{
    return (Box) { x * unit, y * unit, w * unit, h * unit };
}

static Box whole(const Image* m)
{
    return (Box) { 0, 0, (float) m->w, (float) m->h };
}

static void text(const Image* m, float x, float y, const char* s, u32 edge, u32 argb)
{
    art_text(m, x * unit, y * unit, s, edge, argb);
}

static float text_width(const char* s)
{
    return art_width(s) / unit;
}

static int list_h(int page)
{
    return pages[page].n * ROW_H + 24;
}

static int menu_h(int page)
{
    return list_h(page) + 4 + HELP_H;
}

// One of the game's message windows.
static void window(const Image* m, float x, float y, float w, float h)
{
    art_fill(m, box(x + 3, y + 3, w - 6, h - 6), COLOR_BACK);
    art_frame(m, box(x, y, w, h), art_get(ART_WINDOW), 16, 16 * unit, WHITE);
}

static Image backs[2];
static u32 arrow_pixels[2][48 * 48];
static Image arrows[2];

// level: of the bar behind the chosen row, 0 to 255.
static void draw_row(const Image* m, const Image* back, int page, int r, bool chosen, u32 level)
{
    const int option = pages[page].rows[r];
    const float y = 12 + (float) (r * ROW_H);
    const int y0 = (int) (y * unit), y1 = (int) ((y + ROW_H) * unit);
    const char *label, *value;
    bool choice = false;
    char v[24];
    int of, place, i;
    float w;

    memcpy(m->pixels + y0 * m->w, back->pixels + y0 * m->w, (size_t) ((y1 - y0) * m->w) * 4);
    if (option == TO_GRAPHICS) {
        label = "Graphics";
        value = "Open";
    } else if (option == BENCHMARK) {
        place = ps3_bench_place(&of);
        snprintf(v, sizeof(v), place != 0 ? "Stop (%d/%d)" : ps3_bench_wanted() ? "Waiting" : "Start", place, of);
        label = "Benchmark";
        value = v;
    } else if (option == ARCADE) {
        label = ps3_arcade_on() ? "F-ZERO GX" : "F-ZERO AX";
        value = ps3_arcade_wanted() ? "Waiting" : ps3_arcade_on() ? "Return" : "Start";
    } else {
        label = ps3_options[option].label;
        value = ps3_options[option].values[ps3_option(option)];
        choice = true;
    }
    if (chosen) {
        art_fill(m, box(17, y + 2, MENU_W - 34, ROW_H - 4), level << 24 | COLOR_BAR);
    }
    // White letters with a blue edge, those of the game's OPTIONS.
    text(m, 28, y + 4, label, COLOR_GLOW, WHITE);
    w = text_width(value);
    text(m, VALUE_X + (164 - w) / 2, y + 4, value, COLOR_GLOW, WHITE);
    if (choice && chosen) {
        for (i = 0; i < 2; i++) {
            art_copy(m, (int) lroundf((VALUE_X - 10 + 168 * (float) i) * unit), (int) lroundf((y + 2) * unit), arrows[i].pixels,
                     arrows[i].w, arrows[i].h);
        }
    }
}

// all: more than the bar's light changed.
static void draw_menu(Image* m, bool all, u32 level)
{
    const int now = at, page = now >> 8, cursor = now & 0xFF, which = pages[page].rows[cursor];
    const char* const* help = which >= OPT_COUNT ? other_help[which - OPT_COUNT + (which == ARCADE && ps3_arcade_on())]
                                                 : ps3_options[which].help;
    const Image* back = &backs[page];
    char size[40];
    int r, w, h;

    *m = (Image) { menu_pixels, back->w, back->h };
    if (!all) {
        draw_row(m, back, page, cursor, true, level);
        return;
    }
    memcpy(m->pixels, back->pixels, (size_t) (back->w * back->h) * 4);
    for (r = 0; r < pages[page].n; r++) {
        draw_row(m, back, page, r, r == cursor, level);
    }
    ps3_options_size(&w, &h);
    snprintf(size, sizeof(size), "Now %dx%d pixels.", w, h);
    for (r = 0; r < 2; r++) {
        const char* line = r == 1 && (which == OPT_RESOLUTION || which == OPT_ASPECT) ? size : help[r];

        text(m, (MENU_W - text_width(line)) / 2, (float) (list_h(page) + 16 + 15 * r), line, 0, WHITE);
    }
}

// Tenths of a millisecond of the span's work for each of n pictures.
static u32 work(uint64_t span, uint64_t waits, u32 n)
{
    return span > waits ? (u32) ((span - waits) * 10000 / ps3_sys_timebase_freq() / n) : 0;
}

// When the readings began; 0 while they are off. And whether there is a picture of one.
static uint64_t last_now;
static bool have_times;

// The race display's digits at the size they are shown, 0 to 9 and a point. The GP thread draws the times during play, so
// that all it does then is copy these.
typedef struct Digits {
    u32 pixels[11 * 48 * 64];
    int w, h, step, point; // pixels: of a digit, and to the next character
} Digits;

static void make_digits(Digits* g, int which, float size)
{
    const Image* a = art_get(which);
    const bool speed = which == ART_SPEED;
    const Box point = speed ? (Box) { 36, 23, 8, 6 } : (Box) { 48, 64, 8, 12 };
    const float scale = size * unit;
    Image m;
    int d;

    g->w = (int) ceilf(24 * scale);
    g->h = (int) ceilf(32 * scale);
    g->w = g->w > 48 ? 48 : g->w;
    g->h = g->h > 64 ? 64 : g->h;
    g->step = (int) lroundf((speed ? 22 : 19) * scale);
    g->point = (int) lroundf(8 * scale);
    memset(g->pixels, 0, sizeof(g->pixels));
    for (d = 0; d < 10; d++) {
        m = (Image) { g->pixels + d * g->w * g->h, g->w, g->h };
        art_draw(&m, (Box) { 0, 0, 24 * scale, 32 * scale }, a, (Box) { (float) (d % 5 * 24), (float) (d / 5 * 32), 24, 32 }, WHITE);
    }
    m = (Image) { g->pixels + 10 * g->w * g->h, g->w, g->h };
    art_draw(&m, (Box) { 0, (speed ? 23 : 17) * scale, point.w * scale, point.h * scale }, a, point, WHITE);
}

static void digits(const Image* m, float x, float y, const Digits* g, const char* s)
{
    int px = (int) lroundf(x * unit), py = (int) lroundf(y * unit);

    for (; *s != '\0'; s++) {
        if (*s != ' ') {
            art_copy(m, px, py, g->pixels + (*s == '.' ? 10 : *s - '0') * g->w * g->h, g->w, g->h);
        }
        px += *s == '.' ? g->point : g->step;
    }
}

// The race display's blue letters.
static void label(const Image* m, float x, float y, const char* s)
{
    text(m, x, y, s, COLOR_EDGE, COLOR_LABEL);
    text(m, x + 0.4f, y, s, 0, COLOR_LABEL);
}

static const char* const time_names[] = { "GAME", "DRAW", "RSX" };
static Digits speed_digits, time_digits;
static Image times;

// All that takes long, for a screen of this height: at the first present, before the game has much to draw.
static void prepare(u32 screen_h)
{
    const Image* arrow = art_get(ART_ARROW);
    int i;

    unit = (float) screen_h / UNITS;
    art_letters(TEXT * unit, 0.8f * unit);
    make_digits(&speed_digits, ART_SPEED, 0.8f);
    make_digits(&time_digits, ART_TIME, 0.5f);
    for (i = 0; i < 2; i++) {
        const float side = (float) (int) (16 * unit);

        arrows[i] = (Image) { arrow_pixels[i], (int) side, (int) side };
        memset(arrow_pixels[i], 0, sizeof(arrow_pixels[i]));
        art_draw(&arrows[i], (Box) { 0, 0, side, side }, arrow,
                 i == 0 ? whole(arrow) : (Box) { (float) arrow->w, 0, (float) -arrow->w, (float) arrow->h }, WHITE);
        backs[i] = (Image) { back_pixels[i], (int) (MENU_W * unit), (int) ((float) menu_h(i) * unit) };
        memset(backs[i].pixels, 0, (size_t) (backs[i].w * backs[i].h) * 4);
        window(&backs[i], 0, 0, MENU_W, (float) list_h(i));
        window(&backs[i], 0, (float) (list_h(i) + 4), MENU_W, HELP_H);
    }
    times = (Image) { times_back, (int) (TIMES_W * unit + 15) & ~15, (int) (TIMES_H * unit) };
    memset(times_back, 0, sizeof(times_back));
    label(&times, 66, 13, "FPS");
    for (i = 0; i < 3; i++) {
        label(&times, 4, (float) (32 + 16 * i), time_names[i]);
        label(&times, 82, (float) (32 + 16 * i), "ms");
    }
    times.pixels = times_pixels;
}

// Four characters, whatever the value.
static void figure(char line[8], u32 tenths)
{
    tenths = tenths > 999 ? 999 : tenths;
    snprintf(line, 8, tenths < 100 ? " %u.%u" : "%u.%u", tenths / 10, tenths % 10);
}

// True when the picture changed.
static bool draw_times(void)
{
    static uint64_t last[PROF_COUNT];
    static u32 presents;
    uint64_t now = ps3_prof_now(), span = now - last_now, d[PROF_COUNT];
    char line[8];
    u32 v[3], fps;
    int i;

    if (last_now != 0 && ++presents < TIMES_EVERY) {
        return false;
    }
    for (i = 0; i < PROF_COUNT; i++) {
        uint64_t t = ps3_prof.ticks[i];

        d[i] = t - last[i];
        last[i] = t;
    }
    if (last_now != 0) {
        memcpy(times_pixels, times_back, (size_t) (times.w * times.h) * 4);
        fps = (u32) ((uint64_t) presents * 10 * ps3_sys_timebase_freq() / span);
        v[0] = work(span, d[PROF_MAIN_SLEEP] + d[PROF_MAIN_RING], presents);
        v[1] = work(span, d[PROF_GP_IDLE] + d[PROF_GP_RSX] + d[PROF_GP_FLIP], presents);
        v[2] = work(d[PROF_RSX], 0, presents);
        figure(line, fps);
        digits(&times, 2, 2, &speed_digits, line);
        for (i = 0; i < 3; i++) {
            figure(line, v[i]);
            digits(&times, 46, (float) (30 + 16 * i), &time_digits, line);
        }
        have_times = true;
    }
    last_now = now;
    presents = 0;
    return have_times;
}

// The GP thread, at each present. A change during the drawing leaves serial ahead of drawn: the next one draws again.
static void screen(GxRsxScreen* out)
{
    // Of all pictures of either kind: the device takes the pixels when it changes.
    static u32 shown;
    static bool was_open;
    static Image menu;
    static uint64_t longest; // drawing of the menu
    static u32 last_h;
    u32 s = serial;
    const bool art = art_load();

    if (art && out->screen_h != last_h) {
        prepare(out->screen_h);
    }
    // Always: the log of a hang names the last piece of work by it (dev_debug_dump_stall).
    dev_time(true);
    if (open) {
        // The bar's light comes and goes, 16 steps in a second.
        static const u8 levels[16] = { 40, 56, 80, 108, 140, 172, 200, 216, 224, 216, 200, 172, 140, 108, 80, 56 };
        static u32 last_step;
        const u32 step = (u32) (ps3_prof_now() * 16 / ps3_sys_timebase_freq()) % 16;
        const bool all = s != drawn || !was_open || out->screen_h != last_h;

        if (art && (all || step != last_step)) {
            uint64_t t = ps3_prof_now();

            draw_menu(&menu, all, levels[step]);
            t = ps3_prof_now() - t;
            longest = t > longest ? t : longest;
            last_step = step;
            drawn = s;
            shown++;
        }
        out->overlay.pixels = art ? (u32) (uintptr_t) menu.pixels : 0;
        out->overlay.w = (u16) menu.w;
        out->overlay.h = (u16) menu.h;
        // The next reading is not to count the time the menu was open; until then the last one stays.
        last_now = 0;
    } else if (ps3_option(OPT_PERFORMANCE) && art) {
        if (draw_times() || was_open) {
            shown++;
        }
        out->overlay.pixels = have_times ? (u32) (uintptr_t) times_pixels : 0;
        out->overlay.w = (u16) times.w;
        out->overlay.h = (u16) times.h;
        out->overlay.corner = true;
    } else {
        last_now = 0;
        have_times = false;
    }
    if (was_open && !open) {
        ps3_log("menu: a drawing took at most %u us\n", (u32) (longest * 1000000 / ps3_sys_timebase_freq()));
        longest = 0;
    }
    was_open = open;
    last_h = out->screen_h;
    out->overlay.serial = shown;
}

void ps3_menu_init(void)
{
    art_load();
    gx_rsx_set_screen(screen);
}

static void close_menu(u16 down)
{
    open = false;
    closing = down;
    if (changed) {
        changed = false;
        ps3_options_save();
    }
}

static void navigate(u16 down, u8 dir)
{
    const int page = at >> 8, r = at & 0xFF, n = pages[page].n, option = pages[page].rows[r];
    int step = (dir & DIR_LEFT) ? -1 : (dir & DIR_RIGHT) || (down & PAD_BUTTON_A) ? 1 : 0;

    if (dir & DIR_UP) {
        at = AT(page, (r + n - 1) % n);
    } else if (dir & DIR_DOWN) {
        at = AT(page, (r + 1) % n);
    } else if (step > 0 && option == TO_GRAPHICS) {
        at = AT(1, 0);
    } else if (option == BENCHMARK) {
        if (step <= 0) {
            return;
        }
        ps3_bench_toggle();
        close_menu(down);
    } else if (option == ARCADE) {
        if (step <= 0) {
            return;
        }
        ps3_arcade_ask(!ps3_arcade_wanted());
        close_menu(down);
    } else if (step != 0 && option != TO_GRAPHICS) {
        const int values = ps3_options[option].count;

        ps3_option_set(option, (ps3_option(option) + step + values) % values);
        changed = true;
    } else {
        return;
    }
    serial++;
}

static u8 stick_dirs(const PADStatus* s)
{
    u8 d = 0;

    d |= ((s->button & PAD_BUTTON_UP) || s->stickY > STICK_DIR) ? DIR_UP : 0;
    d |= ((s->button & PAD_BUTTON_DOWN) || s->stickY < -STICK_DIR) ? DIR_DOWN : 0;
    d |= ((s->button & PAD_BUTTON_LEFT) || s->stickX < -STICK_DIR) ? DIR_LEFT : 0;
    d |= ((s->button & PAD_BUTTON_RIGHT) || s->stickX > STICK_DIR) ? DIR_RIGHT : 0;
    return d;
}

void ps3_menu_hide(PADStatus status[PAD_MAX_CONTROLLERS])
{
    int c;

    for (c = 0; c < PAD_MAX_CONTROLLERS; c++) {
        status[c].button &= open ? 0 : ~closing;
    }
}

bool ps3_menu_pad(PADStatus status[PAD_MAX_CONTROLLERS], bool select)
{
    static int repeat; // retraces to the next step
    u16 now = 0, down;
    u8 dir = 0, dir_down;
    int c;

    for (c = 0; c < PAD_MAX_CONTROLLERS; c++) {
        if (status[c].err == PAD_ERR_NONE) {
            now |= status[c].button;
            dir |= stick_dirs(&status[c]);
        }
    }
    down = now & ~held;
    dir_down = dir & ~dirs;
    if (dir != dirs) {
        repeat = REPEAT_FIRST;
    } else if ((dir & (DIR_UP | DIR_DOWN)) && --repeat <= 0) {
        dir_down |= dir & (DIR_UP | DIR_DOWN);
        repeat = REPEAT_NEXT;
    }
    held = now;
    dirs = dir;
    // GameCube pads have no SELECT.
    if ((now & PAD_TRIGGER_Z) && (down & PAD_BUTTON_START)) {
        select = true;
    }
    if (open) {
        if ((down & (PAD_BUTTON_B | PAD_BUTTON_X)) && (at >> 8) != 0) {
            // Back to the row that opened the page.
            at = AT(0, 0);
            serial++;
        } else if (select || (down & (PAD_BUTTON_START | PAD_BUTTON_B | PAD_BUTTON_X))) {
            close_menu(down);
        } else {
            navigate(down, dir_down);
        }
    } else if (select) {
        open = true;
        serial++;
    }
    closing &= now;
    ps3_menu_hide(status);
    return open;
}
