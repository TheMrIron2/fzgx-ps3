// The late pictures (late.h).
#include "late.h"

#include <string.h>

#include <dolphin/os.h>
#include <dolphin/vi.h>

#include "prof.h"
#include "sys.h"

#define KEPT 16
#define MAX_RETRACES 8 // more is loading

typedef struct Picture {
    u32 number, retraces;
    uint64_t handler, handled, woken; // from the retrace to its handler, to the wake-up, to the game's thread
    uint64_t parts[LATE_PARTS];
    uint64_t ticks[PROF_COUNT];
    u32 draws, jobs, textures, lists, programs;
} Picture;

static Picture kept[KEPT];
static volatile u32 kept_count, late_count, most_work, picture_count;
static volatile u32 wake_sum, wake_most, wake_count; // microseconds from the retrace to the game's thread

volatile unsigned long long ps3_retrace_raised, ps3_retrace_handled, ps3_retrace_woken;

static u32 to_us(uint64_t ticks)
{
    return (u32) (ticks * 1000000 / ps3_sys_timebase_freq());
}

static void read_counts(Picture* p)
{
    int i;

    for (i = 0; i < PROF_COUNT; i++) {
        p->ticks[i] = ps3_prof.ticks[i];
    }
    p->draws = ps3_prof.list_hits;
    p->jobs = ps3_prof.spu_jobs;
    p->textures = ps3_prof.tex_hashes;
    p->lists = ps3_prof.list_builds;
    p->programs = ps3_prof.program_builds;
}

static void keep(const Picture* p)
{
    u32 n = kept_count;

    kept[n % KEPT] = *p;
    __atomic_store_n(&kept_count, n + 1, __ATOMIC_RELEASE);
}

static void end_picture(uint64_t* parts, uint64_t awake)
{
    static Picture before, last; // the counters at the last picture's end; the last picture
    static u32 last_retrace, last_kept;
    Picture now, p;
    u32 retrace = VIGetRetraceCount(), i, work, wake;

    read_counts(&now);
    p.number = ++picture_count;
    p.retraces = retrace - last_retrace;
    memcpy(p.parts, parts, sizeof(p.parts));
    for (i = 0; i < PROF_COUNT; i++) {
        p.ticks[i] = now.ticks[i] - before.ticks[i];
    }
    p.draws = now.draws - before.draws;
    p.jobs = now.jobs - before.jobs;
    p.textures = now.textures - before.textures;
    p.lists = now.lists - before.lists;
    p.programs = now.programs - before.programs;
    p.handler = ps3_retrace_handled - ps3_retrace_raised;
    p.handled = ps3_retrace_woken - ps3_retrace_handled;
    p.woken = awake - ps3_retrace_woken;
    wake = to_us(awake - ps3_retrace_raised);
    wake_sum += wake;
    wake_count++;
    if (wake > wake_most) {
        wake_most = wake;
    }
    work = 0;
    for (i = 0; i < LATE_PARTS; i++) {
        if (i != LATE_DONE && i != LATE_SHOW) {
            work += to_us(parts[i]);
        }
    }
    if (work > most_work) {
        most_work = work;
    }
    if (p.number > 1 && p.retraces > 1 && p.retraces <= MAX_RETRACES) {
        late_count++;
        // The graphics thread draws a picture during the next one: the one before may hold the cause.
        if (last.number != last_kept) {
            keep(&last);
        }
        keep(&p);
        last_kept = p.number;
    }
    before = now;
    last = p;
    last_retrace = retrace;
}

void ps3_late_mark(int part)
{
    static uint64_t parts[LATE_PARTS], since;
    uint64_t now = ps3_prof_now();

    if (since != 0) {
        parts[part] += now - since;
    }
    since = now;
    if (part == LATE_SHOW) {
        end_picture(parts, now);
        memset(parts, 0, sizeof(parts));
    }
}

void ps3_late_log(unsigned heartbeat)
{
    static u32 seen, last_late;
    u32 count = __atomic_load_n(&kept_count, __ATOMIC_ACQUIRE), late = late_count;

    OSReport("heartbeat %u: %u late pictures; the game's longest picture: %u us; from the retrace to the game: mean %u us, "
             "most %u us\n", heartbeat, late - last_late, most_work, wake_count != 0 ? wake_sum / wake_count : 0,
             wake_most);
    most_work = wake_sum = wake_count = wake_most = 0;
    last_late = late;
    if (count - seen > KEPT) {
        seen = count - KEPT;
    }
    for (; seen != count; seen++) {
        const Picture p = kept[seen % KEPT];
        const uint64_t *a = p.parts, *t = p.ticks;

        OSReport("late: picture %u: %u retraces; game, us: start %u, step %u, order %u, sound %u, scene %u, 2D %u, "
                 "drawn wait %u, end %u, retrace wait %u; asleep %u, other threads %u, interrupt lock %u, ring %u\n",
                 p.number, p.retraces, to_us(a[LATE_START]), to_us(a[LATE_GAME]), to_us(a[LATE_ORDER]),
                 to_us(a[LATE_SOUND]), to_us(a[LATE_DRAW]), to_us(a[LATE_FLAT]), to_us(a[LATE_DONE]),
                 to_us(a[LATE_END]), to_us(a[LATE_SHOW]), to_us(t[PROF_MAIN_SLEEP]), to_us(t[PROF_MAIN_OTHER]),
                 to_us(t[PROF_MAIN_LOCK]), to_us(t[PROF_MAIN_RING]));
        OSReport("late: picture %u: GP, us: draws %u (vertices %u, textures %u), copies %u, presents %u, waits for "
                 "data %u, RSX %u, flip %u; %u cached lists, %u vertex jobs, %u textures read, %u lists converted, "
                 "%u programs built\n",
                 p.number, to_us(t[PROF_DRAW]), to_us(t[PROF_DRAW_VTX]), to_us(t[PROF_DRAW_TEX]), to_us(t[PROF_COPY]),
                 to_us(t[PROF_PRESENT]), to_us(t[PROF_GP_IDLE]), to_us(t[PROF_GP_RSX]), to_us(t[PROF_GP_FLIP]),
                 p.draws, p.jobs, p.textures, p.lists, p.programs);
        OSReport("late: picture %u: after the last retrace, us: handler %u, wake-up %u, game %u\n", p.number,
                 to_us(p.handler), to_us(p.handled), to_us(p.woken));
    }
}
