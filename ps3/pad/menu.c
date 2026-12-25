// The options' menu and the times in the corner. The game thread runs the menu; the GP thread draws both, as pictures that
// the presents show over the game (gx_rsx_set_screen). After melee-ps3's menu.
#include "menu.h"

#include <stdio.h>
#include <string.h>

#include "../gx/backend.h"
#include "../os/bench.h"
#include "../os/options.h"
#include "../os/prof.h"
#include "../os/sys.h"

// Rows are a multiple of 16 pixels (64 bytes), as the RSX's linear textures want.
#define MENU_W 448
#define MENU_H 270
#define TIMES_W 176
#define TIMES_H 83
#define MARGIN 14
#define CELL_W 12
#define LINE_H 22
#define VALUE_X 280
// Presents between two readings of the times.
#define TIMES_EVERY 30
#define STICK_DIR 48

#define COLOR_BORDER 0xFF4878D0u
#define COLOR_PANEL 0xE0081020u
#define COLOR_TITLE 0xFFFFD040u
#define COLOR_TEXT 0xFFFFFFFFu
#define COLOR_DIM 0xFFA0B0C8u
#define COLOR_CURSOR 0xFF2850A8u

enum { DIR_UP = 1, DIR_DOWN = 2, DIR_LEFT = 4, DIR_RIGHT = 8 };

// 5 x 7 pixels a character, a byte a row, bit 4 at the left. Drawn at twice the size.
static const struct {
    char c;
    u8 row[7];
} font[] = {
    { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } }, { 'B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
    { 'C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } }, { 'D', { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
    { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } }, { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
    { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } }, { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } }, { 'J', { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C } },
    { 'K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } }, { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
    { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } }, { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
    { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } }, { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
    { 'Q', { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D } }, { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
    { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } }, { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } }, { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
    { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A } }, { 'X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
    { 'Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 } }, { 'Z', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F } },
    { '0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } }, { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { '2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } }, { '3', { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E } },
    { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } }, { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
    { '6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } }, { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
    { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } }, { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },
    { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } }, { ',', { 0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08 } },
    { ':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 } }, { '-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
    { '/', { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00 } }, { '\'', { 0x0C, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 } },
    { '<', { 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 } }, { '>', { 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 } },
};

typedef struct Image {
    u32* pixels;
    int w, h;
} Image;

static u32 menu_pixels[MENU_W * MENU_H] __attribute__((aligned(128)));
static u32 times_pixels[TIMES_W * TIMES_H] __attribute__((aligned(128)));

// A page's rows: options, or another page. The menu has what a player can see or may want to choose. Ways of drawing that
// leave the picture as it is are always on; only the setting "options" turns them off, to measure them.
#define TO_GRAPHICS OPT_COUNT
#define BENCHMARK (OPT_COUNT + 1)
static const struct {
    const char* title;
    int n, rows[6];
} pages[] = {
    { "PS3 OPTIONS", 6, { OPT_RESOLUTION, TO_GRAPHICS, OPT_BUTTONS, OPT_FRAME_OVERLAP, OPT_PERFORMANCE, BENCHMARK } },
    { "GRAPHICS", 5, { OPT_LAYERS, OPT_GLOW, OPT_HUD, OPT_ANISO, OPT_SMOOTH } },
};
#define AT(page, row) ((page) << 8 | (row))
// The help of the rows that are not options.
static const char* const other_help[][2] = {
    { "HOW THE PICTURE IS DRAWN: AS THE", "GAMECUBE DID, OR AS THE PS3 WOULD." },
    { "TIMES A RACE ON EVERY COURSE. BEGINS", "AT THE TITLE OR THE MAIN MENU." },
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

static void fill(const Image* m, int x, int y, int w, int h, u32 argb)
{
    int i, j;

    for (j = y; j < y + h; j++) {
        for (i = x; i < x + w; i++) {
            m->pixels[j * m->w + i] = argb;
        }
    }
}

static void panel(const Image* m)
{
    fill(m, 0, 0, m->w, m->h, COLOR_BORDER);
    fill(m, 2, 2, m->w - 4, m->h - 4, COLOR_PANEL);
}

static void text(const Image* m, int x, int y, const char* s, u32 argb)
{
    for (; *s != '\0' && x + CELL_W <= m->w; s++, x += CELL_W) {
        size_t g;
        int r, c;

        for (g = 0; g < sizeof(font) / sizeof(font[0]) && font[g].c != *s; g++) {
        }
        for (r = 0; g < sizeof(font) / sizeof(font[0]) && r < 7; r++) {
            for (c = 0; c < 5; c++) {
                if ((font[g].row[r] >> (4 - c)) & 1) {
                    fill(m, x + 2 * c, y + 2 * r, 2, 2, argb);
                }
            }
        }
    }
}

static void draw_menu(void)
{
    const Image m = { menu_pixels, MENU_W, MENU_H };
    const int now = at, page = now >> 8, cursor = now & 0xFF, which = pages[page].rows[cursor];
    const char* const* help = which >= OPT_COUNT ? other_help[which - OPT_COUNT] : ps3_options[which].help;
    int r, y = MARGIN;

    panel(&m);
    text(&m, MARGIN, y, pages[page].title, COLOR_TITLE);
    y += LINE_H + LINE_H / 2;
    for (r = 0; r < pages[page].n; r++, y += LINE_H) {
        const int option = pages[page].rows[r];
        const Ps3Option* o = &ps3_options[option];
        char v[24];
        int of, place;

        if (r == cursor) {
            fill(&m, MARGIN - 6, y - 4, MENU_W - 2 * MARGIN + 12, LINE_H, COLOR_CURSOR);
        }
        if (option == TO_GRAPHICS) {
            text(&m, MARGIN, y, "GRAPHICS", COLOR_TEXT);
            text(&m, VALUE_X, y, "  OPEN >", COLOR_TEXT);
            continue;
        }
        if (option == BENCHMARK) {
            place = ps3_bench_place(&of);
            text(&m, MARGIN, y, "BENCHMARK", COLOR_TEXT);
            snprintf(v, sizeof(v), place != 0 ? "  STOP %d/%d" : ps3_bench_wanted() ? "  WAITING" : "  START", place, of);
            text(&m, VALUE_X, y, v, COLOR_TEXT);
            continue;
        }
        text(&m, MARGIN, y, o->label, COLOR_TEXT);
        snprintf(v, sizeof(v), r == cursor ? "< %s >" : "  %s", o->values[ps3_option(option)]);
        text(&m, VALUE_X, y, v, COLOR_TEXT);
    }
    y = MENU_H - MARGIN - 3 * LINE_H;
    text(&m, MARGIN, y, help[0], COLOR_DIM);
    text(&m, MARGIN, y + LINE_H - 4, help[1], COLOR_DIM);
    text(&m, MARGIN, MENU_H - MARGIN - 14,
         page != 0 ? "LEFT/RIGHT CHANGE    CIRCLE BACK" : "LEFT/RIGHT CHANGE    SELECT CLOSE", COLOR_TITLE);
}

// Tenths of a millisecond of the span's work for each of n pictures.
static u32 work(uint64_t span, uint64_t waits, u32 n)
{
    return span > waits ? (u32) ((span - waits) * 10000 / ps3_sys_timebase_freq() / n) : 0;
}

// When the readings began; 0 while they are off. And whether there is a picture of one.
static uint64_t last_now;
static bool have_times;

// True when the picture changed.
static bool draw_times(void)
{
    static uint64_t last[PROF_COUNT];
    static u32 presents;
    const Image m = { times_pixels, TIMES_W, TIMES_H };
    uint64_t now = ps3_prof_now(), span = now - last_now, d[PROF_COUNT];
    char line[24];
    u32 v;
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
        panel(&m);
        v = (u32) ((uint64_t) presents * 10 * ps3_sys_timebase_freq() / span);
        snprintf(line, sizeof(line), "%u.%u FPS", v / 10, v % 10);
        text(&m, 8, 6, line, COLOR_TITLE);
        v = work(span, d[PROF_MAIN_SLEEP] + d[PROF_MAIN_RING], presents);
        snprintf(line, sizeof(line), "GAME %u.%u MS", v / 10, v % 10);
        text(&m, 8, 25, line, COLOR_TEXT);
        v = work(span, d[PROF_GP_IDLE] + d[PROF_GP_RSX] + d[PROF_GP_FLIP], presents);
        snprintf(line, sizeof(line), "DRAW %u.%u MS", v / 10, v % 10);
        text(&m, 8, 44, line, COLOR_TEXT);
        v = work(d[PROF_RSX], 0, presents);
        snprintf(line, sizeof(line), "RSX  %u.%u MS", v / 10, v % 10);
        text(&m, 8, 63, line, COLOR_TEXT);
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
    u32 s = serial;

    dev_time(ps3_option(OPT_PERFORMANCE) || ps3_bench_on() || gx_rsx_soft_times());
    if (open) {
        if (s != drawn || !was_open) {
            draw_menu();
            drawn = s;
            shown++;
        }
        out->overlay.pixels = (u32) (uintptr_t) menu_pixels;
        out->overlay.w = MENU_W;
        out->overlay.h = MENU_H;
    } else if (ps3_option(OPT_PERFORMANCE)) {
        if (draw_times() || was_open) {
            shown++;
        }
        out->overlay.pixels = have_times ? (u32) (uintptr_t) times_pixels : 0;
        out->overlay.w = TIMES_W;
        out->overlay.h = TIMES_H;
        out->overlay.corner = true;
    } else {
        last_now = 0;
        have_times = false;
    }
    was_open = open;
    out->overlay.serial = shown;
}

void ps3_menu_init(void)
{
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
