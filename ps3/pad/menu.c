// The options' menu and the times in the corner. The game thread runs the menu; the GP thread draws both, as pictures that
// the presents show over the game (gx_rsx_set_screen). After melee-ps3's menu, in the look of the game's own: its stone
// titles, rails and letters (art.h), at the size of the TV's pixels.
#include "menu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../gx/backend.h"
#include "../os/bench.h"
#include "../os/options.h"
#include "../os/prof.h"
#include "../os/sys.h"
#include "art.h"
#include "glyphs.h"

// Lengths in the pictures' own pixels, 540 of which are the screen's height: 2 x 2 of a 1920x1080 screen each.
#define UNITS 540
#define MENU_W 432
#define TIMES_W 120
#define TIMES_H 82
#define HEAD_H 62
#define ROW_H 20
#define LIST_Y (HEAD_H + 4)
#define HELP_H 52
#define FOOT_H 50
#define TEXT 12
#define VALUE_X 236
#define MAX_W 864
#define MAX_H 700
// Presents between two readings of the times.
#define TIMES_EVERY 30
#define STICK_DIR 48

#define WHITE 0xFFFFFFFFu
#define COLOR_BACK 0xA0080A20u
#define COLOR_GLOW 0xFF3838C8u
#define COLOR_BAR 0x0010A8A8u
#define COLOR_LABEL 0xFF00F0FFu
#define COLOR_EDGE 0xFF1010A0u

enum { DIR_UP = 1, DIR_DOWN = 2, DIR_LEFT = 4, DIR_RIGHT = 8 };

static u32 menu_pixels[MAX_W * MAX_H] __attribute__((aligned(128)));
static u32 back_pixels[MAX_W * MAX_H]; // the menu without its texts
static u32 times_pixels[256 * 192] __attribute__((aligned(128)));
static u32 times_back[256 * 192]; // the times without their digits
static float unit; // pixels

// A page's rows: options, or another page. The menu has what a player can see or may want to choose. Ways of drawing that
// leave the picture as it is are always on; only the setting "options" turns them off, to measure them.
#define TO_GRAPHICS OPT_COUNT
#define BENCHMARK (OPT_COUNT + 1)
#define ARCADE (OPT_COUNT + 2)
static const struct {
    const char* title;
    int n, rows[7];
} pages[] = {
    { "OPTIONS", 7, { OPT_RESOLUTION, TO_GRAPHICS, OPT_BUTTONS, OPT_FRAME_OVERLAP, OPT_PERFORMANCE, BENCHMARK, ARCADE } },
    { "GRAPHICS", 3, { OPT_HUD, OPT_ANISO, OPT_SMOOTH } },
};
#define AT(page, row) ((page) << 8 | (row))
// The help of the rows that are not options.
static const char* const other_help[][2] = {
    { "How the 3D picture and the race display", "are drawn." },
    { "Times a race on every course. It begins", "at the title or at the main menu." },
    { "The arcade game, which is on the disc.", "It begins at the title or at the main menu." },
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

static float text(const Image* m, float x, float y, const char* s, u32 argb)
{
    return art_text(m, x * unit, y * unit, TEXT * unit, s, argb) / unit;
}

static float text_width(const char* s)
{
    return art_text(NULL, 0, 0, TEXT * unit, s, 0) / unit;
}

// A title in the game's stone letters. It has one that says OPTIONS; GRAPHICS is made of the letters of others.
static void title(const Image* m, float x, float y, int page)
{
    static const struct {
        short art, from, to;
    } graphics[] = {
        { ART_MACHINE, 235, 255 }, { ART_COURSE, 177, 198 }, { ART_MACHINE, 26, 46 }, { ART_OPTIONS, 23, 43 },
        { ART_MACHINE, 65, 85 },   { ART_MACHINE, 85, 94 },  { ART_MACHINE, 46, 65 }, { ART_MACHINE, 255, 280 },
    };
    const Image* a = art_get(ART_OPTIONS);
    size_t i;

    if (page == 0) {
        art_draw(m, box(x, y, (float) a->w, (float) a->h), a, whole(a), WHITE);
        return;
    }
    for (i = 0; i < sizeof(graphics) / sizeof(graphics[0]); i++) {
        float w = (float) (graphics[i].to - graphics[i].from);

        a = art_get(graphics[i].art);
        art_draw(m, box(x, y, w, (float) a->h), a, (Box) { (float) graphics[i].from, 0, w, (float) a->h }, WHITE);
        x += w;
    }
}

static float key(const Image* m, float x, float y, int glyph, const char* s)
{
    Image g = art_glyph(glyph);

    art_draw(m, box(x, y - 3, 18, 18), &g, whole(&g), WHITE);
    return x + 22 + text(m, x + 22, y, s, WHITE) + 12;
}

static int list_h(int page)
{
    return pages[page].n * ROW_H + 24;
}

static int menu_h(int page)
{
    return LIST_Y + list_h(page) + 4 + HELP_H + 2 + FOOT_H;
}

// White letters with a blue edge, those of the game's OPTIONS.
static void bright(const Image* m, float x, float y, const char* s)
{
    text(m, x - 0.8f, y, s, COLOR_GLOW);
    text(m, x + 0.8f, y, s, COLOR_GLOW);
    text(m, x, y - 0.8f, s, COLOR_GLOW);
    text(m, x, y + 0.8f, s, COLOR_GLOW);
    text(m, x, y, s, WHITE);
}

// One of the game's message windows.
static void window(const Image* m, float x, float y, float w, float h)
{
    art_fill(m, box(x + 3, y + 3, w - 6, h - 6), COLOR_BACK);
    art_frame(m, box(x, y, w, h), art_get(ART_WINDOW), 16, 16 * unit, WHITE);
}

// What stays the same on a page.
static void draw_back(const Image* m, int page)
{
    const Image *slot = art_get(ART_SLOT), *logo = art_get(ART_LOGO);
    const float foot = (float) (menu_h(page) - FOOT_H);
    float x;

    memset(m->pixels, 0, (size_t) (m->w * m->h) * 4);
    for (x = 0; x < MENU_W; x += (float) slot->w) {
        art_draw(m, box(x, 0, (float) slot->w, 62), slot, (Box) { 0, 0, (float) slot->w, 62 }, WHITE);
        // Without the rock above the upper rail.
        art_draw(m, box(x, foot, (float) slot->w, 50), slot, (Box) { 0, 12, (float) slot->w, 50 }, WHITE);
    }
    title(m, 16, 11, page);
    art_draw(m, box(MENU_W - 16 - (float) logo->w * 0.8f, 26, (float) logo->w * 0.8f, (float) logo->h * 0.8f), logo, whole(logo), WHITE);
    window(m, 8, LIST_Y, MENU_W - 16, (float) list_h(page));
    window(m, 8, foot - 2 - HELP_H, MENU_W - 16, HELP_H);
    x = key(m, 134, foot + 17, GLYPH_SQUARE, page != 0 ? "Return" : "Close");
    key(m, x, foot + 17, GLYPH_CROSS, "Enter");
}

// level: of the bar behind the chosen row, 0 to 255.
static void draw_row(const Image* m, const Image* back, int page, int r, bool chosen, u32 level)
{
    const Image* arrow = art_get(ART_ARROW);
    const int option = pages[page].rows[r];
    const float y = LIST_Y + 12 + (float) (r * ROW_H);
    const int y0 = (int) (y * unit), y1 = (int) ((y + ROW_H) * unit);
    const char *label, *value;
    bool arrows = false;
    char v[24];
    int of, place;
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
        label = "F-ZERO AX";
        value = ps3_arcade_wanted() ? "Waiting" : "Start";
    } else {
        label = ps3_options[option].label;
        value = ps3_options[option].values[ps3_option(option)];
        arrows = true;
    }
    if (chosen) {
        art_fill(m, box(17, y + 2, MENU_W - 34, ROW_H - 4), level << 24 | COLOR_BAR);
    }
    bright(m, 28, y + 4, label);
    w = text_width(value);
    bright(m, VALUE_X + (164 - w) / 2, y + 4, value);
    if (arrows && chosen) {
        art_draw(m, box(VALUE_X - 10, y + 2, 16, 16), arrow, whole(arrow), WHITE);
        art_draw(m, box(VALUE_X + 158, y + 2, 16, 16), arrow, (Box) { (float) arrow->w, 0, (float) -arrow->w, (float) arrow->h }, WHITE);
    }
}

// all: more than the bar's light changed.
static void draw_menu(Image* m, u32 screen_h, bool all, u32 level)
{
    static int back_of = -1;
    static u32 back_h;
    const int now = at, page = now >> 8, cursor = now & 0xFF, which = pages[page].rows[cursor];
    const char* const* help = which >= OPT_COUNT ? other_help[which - OPT_COUNT] : ps3_options[which].help;
    const Image back = { back_pixels, (int) (MENU_W * screen_h / UNITS), (int) (menu_h(page) * screen_h / UNITS) };
    const float help_y = (float) (menu_h(page) - FOOT_H - 2 - HELP_H);
    int r;

    unit = (float) screen_h / UNITS;
    *m = (Image) { menu_pixels, back.w, back.h };
    if (back_of != page || back_h != screen_h) {
        draw_back(&back, page);
        back_of = page;
        back_h = screen_h;
    }
    if (!all) {
        draw_row(m, &back, page, cursor, true, level);
        return;
    }
    memcpy(m->pixels, back.pixels, (size_t) (back.w * back.h) * 4);
    for (r = 0; r < pages[page].n; r++) {
        draw_row(m, &back, page, r, r == cursor, level);
    }
    for (r = 0; r < 2; r++) {
        text(m, (MENU_W - text_width(help[r])) / 2, help_y + 12 + 15 * (float) r, help[r], WHITE);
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
    int i;

    for (i = 0; i < 9; i++) {
        if (i != 4) {
            text(m, x + 0.8f * (float) (i % 3 - 1), y + 0.8f * (float) (i / 3 - 1), s, COLOR_EDGE);
        }
    }
    text(m, x, y, s, COLOR_LABEL);
    text(m, x + 0.4f, y, s, COLOR_LABEL);
}

// True when the picture changed.
// Four characters, whatever the value.
static void figure(char line[8], u32 tenths)
{
    tenths = tenths > 999 ? 999 : tenths;
    snprintf(line, 8, tenths < 100 ? " %u.%u" : "%u.%u", tenths / 10, tenths % 10);
}

static bool draw_times(Image* m, u32 screen_h)
{
    static const char* const names[] = { "GAME", "DRAW", "RSX" };
    static uint64_t last[PROF_COUNT];
    static Digits speed, time;
    static u32 presents, back_h;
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
        unit = (float) screen_h / UNITS;
        *m = (Image) { times_back, (int) (TIMES_W * unit + 15) & ~15, (int) (TIMES_H * unit) };
        if (back_h != screen_h) {
            back_h = screen_h;
            make_digits(&speed, ART_SPEED, 0.8f);
            make_digits(&time, ART_TIME, 0.5f);
            memset(times_back, 0, sizeof(times_back));
            label(m, 66, 13, "FPS");
            for (i = 0; i < 3; i++) {
                label(m, 4, (float) (32 + 16 * i), names[i]);
                label(m, 82, (float) (32 + 16 * i), "ms");
            }
        }
        m->pixels = times_pixels;
        memcpy(times_pixels, times_back, (size_t) (m->w * m->h) * 4);
        fps = (u32) ((uint64_t) presents * 10 * ps3_sys_timebase_freq() / span);
        v[0] = work(span, d[PROF_MAIN_SLEEP] + d[PROF_MAIN_RING], presents);
        v[1] = work(span, d[PROF_GP_IDLE] + d[PROF_GP_RSX] + d[PROF_GP_FLIP], presents);
        v[2] = work(d[PROF_RSX], 0, presents);
        figure(line, fps);
        digits(m, 2, 2, &speed, line);
        for (i = 0; i < 3; i++) {
            figure(line, v[i]);
            digits(m, 46, (float) (30 + 16 * i), &time, line);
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
    static Image menu, times;
    static u32 last_h;
    u32 s = serial;
    const bool art = art_load();

    dev_time(ps3_option(OPT_PERFORMANCE) || ps3_bench_on());
    if (open) {
        // The bar's light comes and goes, 16 steps in a second.
        static const u8 levels[16] = { 40, 56, 80, 108, 140, 172, 200, 216, 224, 216, 200, 172, 140, 108, 80, 56 };
        static u32 last_step;
        const u32 step = (u32) (ps3_prof_now() * 16 / ps3_sys_timebase_freq()) % 16;
        const bool all = s != drawn || !was_open || out->screen_h != last_h;

        if (art && (all || step != last_step)) {
            draw_menu(&menu, out->screen_h, all, levels[step]);
            last_step = step;
            drawn = s;
            shown++;
        }
        out->overlay.pixels = art ? (u32) (uintptr_t) menu.pixels : 0;
        out->overlay.w = (u16) menu.w;
        out->overlay.h = (u16) menu.h;
    } else if (ps3_option(OPT_PERFORMANCE) && art) {
        if (draw_times(&times, out->screen_h) || was_open) {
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
    held = now;
    dirs = dir;
    // GameCube pads have no SELECT.
    if ((now & PAD_TRIGGER_Z) && (down & PAD_BUTTON_START)) {
        select = true;
    }
    if (open) {
        if ((down & (PAD_BUTTON_B | PAD_BUTTON_X)) && (at >> 8) != 0) {
            // Back to the row that opened the page.
            at = AT(0, 1);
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
