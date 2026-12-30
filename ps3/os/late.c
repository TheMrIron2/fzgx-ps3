// The late pictures (late.h).
#include "late.h"

#include <stdio.h>
#include <string.h>

#include <dolphin/os.h>
#include <dolphin/vi.h>

#include "../dvd/dvd.h"
#include "load_time.h"
#include "prof.h"
#include "sys.h"

#define KEPT 16
#define MAX_RETRACES 60 // more is the start of the game. 8 hid half a second at the machine settings

#define TASKS 96
#define LARGEST 8

typedef struct Task {
    const char* name;
    uint64_t ticks, usual; // in this picture; the mean of the last 64 or so
} Task;

typedef struct Large {
    const char* name;
    u32 us, usual;
} Large;

typedef struct Picture {
    u32 number, retraces;
    uint64_t handler, handled, woken; // from the retrace to its handler, to the wake-up, to the game's thread
    uint64_t parts[LATE_PARTS];
    uint64_t ticks[PROF_COUNT];
    u32 draws, jobs, textures, lists, programs;
    u32 disk_reads, disk_kb;
    u32 in_tasks; // microseconds
    Large large[LARGEST]; // the pieces furthest above their usual time, then the rest
} Picture;

static Picture kept[KEPT];
static volatile u32 kept_count, late_count, most_work, picture_count;
static volatile u32 wake_sum, wake_most, wake_count; // microseconds from the retrace to the game's thread

volatile unsigned long long ps3_retrace_raised, ps3_retrace_handled, ps3_retrace_woken;

static Task tasks[TASKS];
static u32 task_count, task_depth;
static uint64_t task_ticks; // of the outermost ones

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
    p->disk_reads = ps3_dvd_reads;
    p->disk_kb = ps3_dvd_kb;
}

unsigned long long ps3_load_now(void)
{
    return ps3_prof_now();
}

unsigned ps3_ticks_us(unsigned long long ticks)
{
    return to_us(ticks);
}

unsigned ps3_load_us(unsigned long long began)
{
    return to_us(ps3_prof_now() - began);
}

void ps3_load_read_since(unsigned long long began)
{
    ps3_prof.ticks[PROF_FILE_READ] += ps3_prof_now() - began;
}

void ps3_load_unpack_since(unsigned long long began)
{
    ps3_prof.ticks[PROF_UNPACK] += ps3_prof_now() - began;
}

unsigned long long ps3_late_task_begin(void)
{
    task_depth++;
    return ps3_prof_now();
}

void ps3_late_task_end(const char* name, unsigned long long began)
{
    // Where each name was last: a thousand of these end in a picture. A name's place may hold another's.
    static u8 places[256];
    uint64_t took = ps3_prof_now() - began;
    u32 at = ((u32) (uintptr_t) name ^ (u32) (uintptr_t) name >> 8) & 255, i = places[at], k;

    if (--task_depth == 0) {
        task_ticks += took;
    }
    if (i >= task_count || tasks[i].name != name) {
        for (k = 0; k < task_count && tasks[k].name != name; k++) {
        }
        if (k == task_count) {
            if (task_count == TASKS) {
                return;
            }
            tasks[task_count++].name = name;
        }
        i = k;
        places[at] = (u8) i;
    }
    tasks[i].ticks += took;
}

static void end_tasks(Picture* p)
{
    u32 i, k, n = 0;

    p->in_tasks = to_us(task_ticks);
    task_ticks = 0;
    memset(p->large, 0, sizeof(p->large));
    for (i = 0; i < task_count; i++) {
        Task* t = &tasks[i];
        Large l = { t->name, to_us(t->ticks), to_us(t->usual) };
        int over = (int) l.us - (int) l.usual;

        for (k = n; k > 0 && (int) p->large[k - 1].us - (int) p->large[k - 1].usual < over; k--) {
            if (k < LARGEST) {
                p->large[k] = p->large[k - 1];
            }
        }
        if (k < LARGEST) {
            p->large[k] = l;
            n += n < LARGEST;
        }
        t->usual += (int64_t) (t->ticks - t->usual) / 64;
        t->ticks = 0;
    }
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
    p.disk_reads = now.disk_reads - before.disk_reads;
    p.disk_kb = now.disk_kb - before.disk_kb;
    end_tasks(&p);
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
#ifdef CALL_TIMES
    ps3_calltimes_end(p.number, to_us(parts[LATE_GAME]) > 20000);
#endif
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

// What the pieces usually take, from 100 us.
static void log_usual(unsigned heartbeat)
{
    char line[400];
    u32 i, us;
    int at = 0;

    line[0] = '\0';
    for (i = 0; i < task_count && at < (int) sizeof(line) - 60; i++) {
        us = to_us(tasks[i].usual);
        if (us >= 100) {
            at += snprintf(line + at, sizeof(line) - at, ", %.40s %u", tasks[i].name, us);
        }
    }
    OSReport("heartbeat %u: tasks, usual us: %u of them%s\n", heartbeat, task_count, line);
}

void ps3_late_log(unsigned heartbeat)
{
    static u32 seen, last_late, last_repeats, last_catch_ups;
    u32 count = __atomic_load_n(&kept_count, __ATOMIC_ACQUIRE), late = late_count;

    OSReport("heartbeat %u: %u late pictures; the game's longest picture: %u us; from the retrace to the game: mean %u us, "
             "most %u us\n", heartbeat, late - last_late, most_work, wake_count != 0 ? wake_sum / wake_count : 0,
             wake_most);
    OSReport("heartbeat %u: the screen repeated a picture at %u retraces; %u pictures began at once, to catch up\n", heartbeat,
             ps3_prof.repeats - last_repeats, ps3_prof.catch_ups - last_catch_ups);
    if (ps3_prof.late_flips[0] + ps3_prof.late_flips[1] + ps3_prof.late_flips[2] != 0) {
        OSReport("heartbeat %u: ended late so far: %u after a wait for the RSX; with 0, 1, 2 flips to come: %u, %u, %u; %u waits to be no picture behind\n", heartbeat,
                 ps3_prof.late_waited, ps3_prof.late_flips[0], ps3_prof.late_flips[1], ps3_prof.late_flips[2], ps3_prof.drains);
    }
    last_repeats = ps3_prof.repeats;
    last_catch_ups = ps3_prof.catch_ups;
    most_work = wake_sum = wake_count = wake_most = 0;
    last_late = late;
#ifdef CALL_TIMES
    ps3_calltimes_log();
#endif
    if (heartbeat % 10 == 0) {
        log_usual(heartbeat);
    }
    if (count - seen > KEPT) {
        seen = count - KEPT;
    }
    for (; seen != count; seen++) {
        const Picture p = kept[seen % KEPT];
        const Large* l = p.large;
        char line[LARGEST * 72 + 1];
        int at;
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
        if (t[PROF_FILE_READ] != 0 || t[PROF_UNPACK] != 0) {
            OSReport("late: picture %u: files, us: waits for reads %u, unpacking %u; %u reads of the disk, %u KB\n", p.number,
                     to_us(t[PROF_FILE_READ]), to_us(t[PROF_UNPACK]), p.disk_reads, p.disk_kb);
        }
        for (at = 0; l < p.large + LARGEST && l->name != NULL; l++) {
            at += snprintf(line + at, sizeof(line) - at, ", %.40s %u (%u)", l->name, l->us, l->usual);
        }
        line[at] = '\0';
        OSReport("late: picture %u: tasks, us (usual): all %u%s\n", p.number, p.in_tasks, line);
    }
}
