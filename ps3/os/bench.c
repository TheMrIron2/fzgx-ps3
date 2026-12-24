// The benchmark (bench.h).
#include "bench.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/os.h>
#include <dolphin/vi.h>

#include "../gx/fe.h"
#include "prof.h"
#include "sys.h"

#define MAX_COURSES 32
#define MAX_PICTURES 10800 // the demo race lasts 11,040
#define WINDOW 60
#define START 30         // a scene's first pictures convert its textures: reported apart

enum { WHOLE, MAIN, GP, RSX, RSX_WORK, KINDS };

static const char* const kind_names[KINDS] = { "whole", "main thread works", "GP thread works", "GP waits for the RSX",
                                               "RSX works" };

// All of the game's courses, those with the fewest measurements first.
static int courses[MAX_COURSES] = { 15, 17, 8, 9, 5, 21, 24, 28, 16, 29, 1, 3, 14, 27, 25, 26, 7, 13, 10, 11 };
static volatile int at = -1; // the GP thread reads these three too
static int ncourses = 20;
static u32 pictures;
static volatile bool ended = true;
static volatile bool wanted;
static bool started; // the course's first picture was seen

static u32 count, late, last_retrace, first_retrace, window, worst, worst_at;
static u32 us[KINDS][MAX_PICTURES]; // microseconds
// The slowest pictures, with what the GP thread did in them.
#define SLOWEST 6
enum { LISTS, TEXTURES, KB, PROGRAMS, COUNTS };

typedef struct Slow {
    u32 at, whole;
    uint64_t ticks[PROF_COUNT];
    u32 counts[COUNTS];
} Slow;

static Slow slow[SLOWEST];
static u32 last_counts[COUNTS];

static u32 start_left, first_read, first_kept, first_idle;
static uint64_t start_now;
static uint64_t last_now, last_ticks[PROF_COUNT];

static bool next_number(const char** p, u32* value)
{
    *p += strcspn(*p, "0123456789");
    if (**p == '\0') {
        return false;
    }
    *value = (u32) strtoul(*p, NULL, 10);
    *p += strspn(*p, "0123456789");
    return true;
}

static void read_setting(void)
{
    char text[256];
    const char* p = text;
    int n = 0;
    u32 value;

    if (!ps3_sys_setting("bench", text, sizeof(text))) {
        return;
    }
    if (!next_number(&p, &pictures) || pictures == 0) {
        return;
    }
    if (pictures > MAX_PICTURES) {
        pictures = MAX_PICTURES;
    }
    while (n < MAX_COURSES && next_number(&p, &value)) {
        courses[n++] = (int) value;
    }
    if (n != 0) {
        ncourses = n;
    }
    ended = false;
    OSReport("bench: %d courses, %u pictures each\n", ncourses, pictures);
}

void ps3_bench_toggle(void)
{
    if (ps3_bench_on()) {
        ps3_bench_stop();
    } else {
        wanted = !wanted;
    }
}

int ps3_bench_wanted(void)
{
    return wanted;
}

void ps3_bench_begin(void)
{
    if (pictures == 0) {
        pictures = 2700; // 45 seconds
    }
    wanted = false;
    at = -1;
    count = start_left = 0;
    started = false;
    ended = false;
    OSReport("bench: %d courses, %u pictures each, from the menu\n", ncourses, pictures);
}

void ps3_bench_stop(void)
{
    ended = true;
    OSReport("bench: stopped at course %d of %d\n", at + 1, ncourses);
}

int ps3_bench_place(int* of)
{
    *of = ncourses;
    return ps3_bench_on() ? at + 1 : 0;
}

void ps3_bench_seed(unsigned* seed)
{
    static bool read;

    if (!read) {
        read = true;
        read_setting();
    }
    if (!ended) {
        *seed = 1;
    }
}

int ps3_bench_on(void)
{
    return at >= 0 && !ended;
}

int ps3_bench_course(int chosen)
{
    char loader[128];

    if (ended) {
        return chosen;
    }
    if (++at == ncourses) {
        ended = true;
        OSReport("bench: end\n");
        if (ps3_sys_setting("return", loader, sizeof(loader))) {
            ps3_sys_quit();
        }
        return chosen;
    }
    count = 0;
    return courses[at];
}

// The game's random state and frame counters (game_main.c).
extern u32 lbl_801A63C0, lbl_801A66A0, lbl_801A66A4, lbl_801A66A8, lbl_801A66C0,
    lbl_801A66C8;

void ps3_bench_restart(void)
{
    if (ps3_bench_on()) {
        lbl_801A63C0 = 1;
        lbl_801A66A0 = lbl_801A66A4 = lbl_801A66A8 = lbl_801A66C0 = lbl_801A66C8 = 0;
    }
}

static u32 to_us(uint64_t ticks)
{
    return (u32) (ticks * 1000000 / ps3_sys_timebase_freq());
}

static int compare(const void* a, const void* b)
{
    u32 x = *(const u32*) a, y = *(const u32*) b;

    return x < y ? -1 : x > y;
}

static void read_counts(u32* c)
{
    c[LISTS] = ps3_prof.list_builds;
    c[TEXTURES] = ps3_prof.tex_hashes;
    c[KB] = (u32) (ps3_prof.upload_bytes >> 10);
    c[PROGRAMS] = ps3_prof.program_builds;
}

static void keep_slow(u32 picture, u32 whole, const uint64_t* d)
{
    Slow* least = &slow[0];
    u32 now[COUNTS];
    int i;

    for (i = 1; i < SLOWEST; i++) {
        if (slow[i].whole < least->whole) {
            least = &slow[i];
        }
    }
    if (whole <= least->whole) {
        return;
    }
    read_counts(now);
    least->at = picture;
    least->whole = whole;
    memcpy(least->ticks, d, sizeof(least->ticks));
    for (i = 0; i < COUNTS; i++) {
        least->counts[i] = now[i] - last_counts[i];
    }
}

static void report_slow(void)
{
    int i;

    for (i = 0; i < SLOWEST; i++) {
        const Slow* w = &slow[i];
        const uint64_t* t = w->ticks;

        OSReport("bench: course %d: slow picture %u: %u us; GP: TEV %u, XF %u, state %u, vertices %u, constants %u, "
                 "textures %u, copies %u, presents %u; waits for data %u, RSX %u, flip %u; %u lists converted, "
                 "%u textures read, %u KB sent, %u programs built\n",
                 courses[at], w->at, w->whole, to_us(t[PROF_DRAW_TEV]), to_us(t[PROF_DRAW_XF]),
                 to_us(t[PROF_DRAW_STATE]), to_us(t[PROF_DRAW_VTX]), to_us(t[PROF_DRAW_CONST]),
                 to_us(t[PROF_DRAW_TEX]), to_us(t[PROF_COPY]), to_us(t[PROF_PRESENT]), to_us(t[PROF_GP_IDLE]),
                 to_us(t[PROF_GP_RSX]), to_us(t[PROF_GP_FLIP]), w->counts[LISTS], w->counts[TEXTURES], w->counts[KB],
                 w->counts[PROGRAMS]);
    }
}

static void report(void)
{
    u32 retraces = last_retrace - first_retrace, read, kept, idle;
    int k;

    // Late: on the screen for more than one retrace. The slowest second: the WINDOW pictures that took the longest.
    OSReport("bench: course %d: %u pictures in %u retraces, %u late, slowest second %u.%u fps from picture %u\n",
             courses[at], count, retraces, late, worst != 0 ? WINDOW * 1000000u / worst : 0,
             worst != 0 ? (u32) (WINDOW * 10000000ull / worst % 10) : 0, worst_at);
    for (k = 0; k < KINDS; k++) {
        uint64_t sum = 0;
        u32 i;

        for (i = 0; i < count; i++) {
            sum += us[k][i];
        }
        qsort(us[k], count, sizeof(us[k][0]), compare);
        OSReport("bench: course %d: %s, us a picture: mean %u, median %u, 99%% %u, most %u\n", courses[at],
                 kind_names[k], (u32) (sum / count), us[k][count / 2], us[k][count - 1 - count / 100],
                 us[k][count - 1]);
    }
    if (fe_counts(&read, &kept, &idle)) {
        OSReport("bench: course %d: command reader, a picture: %u register writes read, %u passed on, %u us idle\n",
                 courses[at], (read - first_read) / count, (kept - first_kept) / count, (idle - first_idle) / count);
    }
    report_slow();
}

static u32 less(uint64_t span, uint64_t waits)
{
    return span > waits ? to_us(span - waits) : 0;
}

int ps3_bench_picture(void)
{
    uint64_t now = ps3_prof_now(), d[PROF_COUNT], span = now - last_now;
    u32 retrace = VIGetRetraceCount(), n = retrace - last_retrace;
    int i;

    if (!ps3_bench_on()) {
        return 0;
    }
    if (count == 0 && !started) {
        started = true;
        start_left = START;
        start_now = now;
        return 1;
    } else if (start_left != 0) {
        if (--start_left != 0) {
            return 0;
        }
    } else if (count >= pictures) {
        return 2;
    } else {
        for (i = 0; i < PROF_COUNT; i++) {
            d[i] = ps3_prof.ticks[i] - last_ticks[i];
        }
        us[WHOLE][count] = to_us(span);
        us[MAIN][count] = less(span, d[PROF_MAIN_SLEEP] + d[PROF_MAIN_RING]);
        us[GP][count] = less(span, d[PROF_GP_IDLE] + d[PROF_GP_RSX] + d[PROF_GP_FLIP]);
        us[RSX][count] = to_us(d[PROF_GP_RSX]);
        us[RSX_WORK][count] = to_us(d[PROF_RSX]);
        keep_slow(count, us[WHOLE][count], d);
        late += n > 1;
        window += us[WHOLE][count];
        if (count >= WINDOW) {
            window -= us[WHOLE][count - WINDOW];
        }
        if (count >= WINDOW - 1 && window > worst) {
            worst = window;
            worst_at = count - (WINDOW - 1);
        }
        count++;
    }
    for (i = 0; i < PROF_COUNT; i++) {
        last_ticks[i] = ps3_prof.ticks[i];
    }
    read_counts(last_counts);
    last_now = now;
    last_retrace = retrace;
    if (count == 0) {
        first_retrace = retrace;
        fe_counts(&first_read, &first_kept, &first_idle);
        late = worst = worst_at = window = 0;
        memset(slow, 0, sizeof(slow));
        OSReport("bench: course %d: the first %u pictures took %u ms\n", courses[at], START, to_us(now - start_now) / 1000);
        return 0;
    }
    if (count == pictures) {
        started = false;
        report();
        return 2;
    }
    return 0;
}
