// The SDK's VI calls on the PS3 display. Each vertical blank raises the retrace interrupt: the game's callbacks
// run around it, and a flushed frame buffer goes to the GP thread to be shown (the RSX belongs to that thread).
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ps3_dolphin.h>

#include "../gx/backend.h"
#include "../gx/fe.h"
#include "../gx/gp.h"
#include "../gx/listjob.h"
#include "../gx/rsxdev.h"
#include "../gx/smooth_shared.h"
#include "../gx/texjob.h"
#include "../gx/vxjob.h"
#include "../os/diag.h"
#include "../os/intr.h"
#include "../os/late.h"
#include "../os/prof.h"
#include "../os/sync.h"
#include "../os/sys.h"
#include "../os/thread.h"

#define GP_RING_SIZE (1u << 20)

static VIRetraceCallback pre_callback;
static VIRetraceCallback post_callback;
static OSThreadQueue retrace_queue;
static volatile u32 retrace_count;
static void* next_buffer;
static bool flush_pending;
static bool black = true;

static void raise_retrace(void)
{
    ps3_diag.vblanks++;
    ps3_retrace_raised = ps3_prof_now();
    ps3_intr_raise(PS3_INTR_VI);
}

static void retrace(void)
{
    u32 count = ++retrace_count;

    ps3_retrace_handled = ps3_prof_now();

    if (count == 1) {
        OSReport("VI: first retrace\n");
    }
    ps3_diag_at.intr_site = "VI pre-retrace callback";
    if (pre_callback != NULL) {
        pre_callback(count);
    }
    ps3_diag_at.intr_site = "VI present";
    if (flush_pending) {
        flush_pending = false;
        if (!black && next_buffer != NULL) {
            gp_post_present(OSCachedToPhysical(next_buffer));
        }
    }
    ps3_diag_at.intr_site = "VI post-retrace callback";
    if (post_callback != NULL) {
        post_callback(count);
    }
    ps3_diag_at.intr_site = "VI wakeup";
    ps3_retrace_woken = ps3_prof_now();
    OSWakeupThread(&retrace_queue);
    ps3_diag_at.intr_site = "VI XMB poll";
    if (ps3_sys_poll()) {
        gp_stop();
        ps3_sys_exit();
    }
    gx_rsx_set_overlay(ps3_sys_overlay());
}

// The call trace build's main thread: its open calls (outermost first) and its last function entries.
static void log_calltrace(u32 n)
{
    char line[PS3_CALLTRACE_DEPTH * 9 + 1];
    unsigned calls = ps3_diag.main_calls, depth = ps3_diag.main_depth;
    unsigned kept = depth < PS3_CALLTRACE_DEPTH ? depth : PS3_CALLTRACE_DEPTH;
    unsigned i, len = 0;

    // The innermost 40 fit OSReport's 512 bytes.
    for (i = kept > 40 ? kept - 40 : 0; i < kept; i++) {
        len += snprintf(line + len, sizeof(line) - len, " %08x", (u32) (uintptr_t) ps3_diag_at.main_stack[i]);
    }
    line[len] = '\0';
    OSReport("heartbeat %u: main %u calls, depth %u, stack%s\n", n, calls, depth, line);
    len = 0;
    for (i = 0; i < PS3_CALLTRACE_RECENT; i++) {
        len += snprintf(line + len, sizeof(line) - len, " %08x",
                        (u32) (uintptr_t) ps3_diag_at.main_recent[(calls + i) % PS3_CALLTRACE_RECENT]);
    }
    line[len] = '\0';
    OSReport("heartbeat %u: main last calls%s\n", n, line);
    if (ps3_diag.watch_hit) {
        kept = ps3_diag.watch_depth < PS3_CALLTRACE_DEPTH ? ps3_diag.watch_depth : PS3_CALLTRACE_DEPTH;
        len = 0;
        for (i = kept > 32 ? kept - 32 : 0; i < kept; i++) {
            len += snprintf(line + len, sizeof(line) - len, " %08x", (u32) (uintptr_t) ps3_diag_at.watch_stack[i]);
        }
        line[len] = '\0';
        OSReport("heartbeat %u: watch %p became %#llx at fn %08x site %08x on %s; main stack%s\n", n,
                 (void*) ps3_diag_at.watch, ps3_diag.watch_seen, (u32) (uintptr_t) ps3_diag_at.watch_fn,
                 (u32) (uintptr_t) ps3_diag_at.watch_site, ps3_diag.watch_on_main ? "main" : "another thread", line);
    }
}

// The share of the last second each GP and main thread phase took (prof.h), and the draw counts behind them.
static void log_profile(u32 n, const GpStats* gs, const GxRsxStats* rs)
{
    static ListTimes last_times;
    static uint64_t last_now, last[PROF_COUNT], last_bytes;
    static u32 last_draws, last_batchable, last_reuses, last_reloads, last_vp, last_uploads, last_presents;
    static u32 last_batched, last_rsx, last_alpha, last_hits, last_builds, last_runs, last_evictions, last_tex_hashes, last_alphas, last_known, last_kept;
    static u32 last_tex_evictions, last_tex_waits, last_tex_failures, last_indirect, last_tev_setups, last_tev_builds;
    static u32 last_spu_jobs, last_spu_ppe, last_spu_waits;
    static u32 last_dst_one;
    static uint64_t last_spu_ticks, last_kinds[DEV_KINDS];
    uint64_t now = ps3_prof_now(), d[PROF_COUNT], span = now - last_now, other;
    u32 pm[PROF_COUNT], kinds[DEV_KINDS], i;

    for (i = 0; i < PROF_COUNT; i++) {
        uint64_t v = ps3_prof.ticks[i];

        d[i] = v - last[i];
        last[i] = v;
        pm[i] = span != 0 ? (u32) (d[i] * 1000 / span) : 0;
    }
    other = d[PROF_DRAW_TEV] + d[PROF_DRAW_XF] + d[PROF_DRAW_STATE] + d[PROF_DRAW_VTX] + d[PROF_DRAW_CONST] +
            d[PROF_DRAW_TEX];
    other = d[PROF_DRAW] > other ? d[PROF_DRAW] - other : 0;
    if (last_now != 0) {
        // Per mille of the second; RSX waits partly fall inside the draw phases (ring fences, evictions).
        OSReport("heartbeat %u: GP per mille: draws %u (TEV %u, XF %u, state %u, vertices %u, constants %u, "
                 "textures %u, RSX commands %u), EFB copies %u, presents %u (flip waits %u); waits for data %u, "
                 "for RSX labels %u; main: asleep %u, ring full %u; per second: %u presents, %u draws, %u with no "
                 "register write since the last, %u batched, %u RSX draws, %u with the last draw's state, %u XF "
                 "reloads, %u VP loads, %u texture uploads of %u KB\n",
                 n, pm[PROF_DRAW], pm[PROF_DRAW_TEV], pm[PROF_DRAW_XF], pm[PROF_DRAW_STATE], pm[PROF_DRAW_VTX],
                 pm[PROF_DRAW_CONST], pm[PROF_DRAW_TEX], (u32) (span != 0 ? other * 1000 / span : 0),
                 pm[PROF_COPY], pm[PROF_PRESENT], pm[PROF_GP_FLIP], pm[PROF_GP_IDLE], pm[PROF_GP_RSX],
                 pm[PROF_MAIN_SLEEP], pm[PROF_MAIN_RING], rs->presents - last_presents, gs->draws - last_draws,
                 ps3_prof.batchable - last_batchable, ps3_prof.batched - last_batched, rs->rsx_draws - last_rsx,
                 ps3_prof.state_reuses - last_reuses,
                 ps3_prof.xf_reloads - last_reloads, rs->vp_loads - last_vp,
                 rs->texture_uploads - last_uploads, (u32) ((ps3_prof.upload_bytes - last_bytes) >> 10));
        // OSReport keeps 511 characters: the caches get their own line.
        if (list_times.lists != last_times.lists || list_times.parts != last_times.parts) {
            OSReport("heartbeat %u: lists by the SPUs: %u, parts of textures: %u, %u waits of %u us\n", n, list_times.lists - last_times.lists,
                     list_times.parts - last_times.parts,
                     list_times.waits - last_times.waits,
                     (u32) ((list_times.waited - last_times.waited) * 1000000 / ps3_sys_timebase_freq()));
        }
        last_times = list_times;
        OSReport("heartbeat %u: GP per mille, of the vertices: finding lists %u, alphas %u (%u a second worked out), programs %u, places %u, cut quads %u; setups a second: %u known, %u kept; layers that waited so far %u, lost %u\n", n,
                 pm[PROF_VTX_FIND], pm[PROF_VTX_ALPHA], ps3_prof.alphas - last_alphas, pm[PROF_VTX_PROG], pm[PROF_VTX_BIND], pm[PROF_VTX_CUT],
                 ps3_prof.setups_known - last_known, ps3_prof.setups_kept - last_kept, ps3_prof.layers_waited, ps3_prof.layers_lost);
        OSReport("heartbeat %u: per second: display lists: %u drawn from the vertex cache, %u converted, %u run as "
                 "commands, %u evicted; textures: %u hashes, %u evicted, %u waits, %u not found; %u indirect TEVs, "
                 "%u alpha passes, %u draws without one; "
                 "TEV setups %u, %u built; vertex jobs: %u on the SPU, %u on the PPE, %u waits (%u per mille)\n",
                 n, ps3_prof.list_hits - last_hits, ps3_prof.list_builds - last_builds, ps3_prof.list_runs - last_runs,
                 ps3_prof.list_evictions - last_evictions, ps3_prof.tex_hashes - last_tex_hashes,
                 ps3_prof.tex_evictions - last_tex_evictions, ps3_prof.tex_waits - last_tex_waits,
                 ps3_prof.tex_failures - last_tex_failures, ps3_prof.indirect_tevs - last_indirect,
                 rs->dst_alpha_draws - last_alpha, rs->dst_one_draws - last_dst_one,
                 ps3_prof.tev_setups - last_tev_setups, ps3_prof.tev_builds - last_tev_builds,
                 ps3_prof.spu_jobs - last_spu_jobs, ps3_prof.spu_ppe - last_spu_ppe,
                 ps3_prof.spu_waits - last_spu_waits,
                 (u32) (span != 0 ? (ps3_prof.spu_wait_ticks - last_spu_ticks) * 1000 / span : 0));
        if (d[PROF_RSX] != 0 && rs->presents != last_presents) {
            OSReport("heartbeat %u: RSX: %u us a picture\n", n,
                     (u32) (d[PROF_RSX] * 1000000 / ps3_sys_timebase_freq() / (rs->presents - last_presents)));
            for (i = 0; i < DEV_KINDS; i++) {
                kinds[i] = (u32) ((ps3_prof.rsx_kinds[i] - last_kinds[i]) * 1000000 / ps3_sys_timebase_freq() /
                                  (rs->presents - last_presents));
            }
            OSReport("heartbeat %u: RSX, us a picture: solid %u, haze %u, clear %u, light %u, shimmer %u, flat %u, copies %u, "
                     "show %u, depths %u\n", n, kinds[DEV_KIND_SOLID], kinds[DEV_KIND_HAZE], kinds[DEV_KIND_CLEAR],
                     kinds[DEV_KIND_LIGHT], kinds[DEV_KIND_SHIMMER], kinds[DEV_KIND_FLAT], kinds[DEV_KIND_COPY], kinds[DEV_KIND_SHOW],
                     kinds[DEV_KIND_DEPTH]);
        }
    }
    if (rs->presents != last_presents) {
        static u32 last_lists, last_unseen, last_away, last_empty;
        u32 lists, unseen, away, empty;

        if (fe_lists(&lists, &unseen, &away, &empty)) {
            OSReport("heartbeat %u: lists, a picture: %u called, %u of them with nothing in the picture, %u of these facing away; "
                     "%u draws without an area left out\n", n,
                     (lists - last_lists) / (rs->presents - last_presents),
                     (unseen - last_unseen) / (rs->presents - last_presents),
                     (away - last_away) / (rs->presents - last_presents), (empty - last_empty) / (rs->presents - last_presents));
            last_away = away;
            last_empty = empty;
            last_lists = lists;
            last_unseen = unseen;
        }
        {
            static u32 last_held, last_why[FE_WHYS];
            u32 held, why[FE_WHYS], pictures = rs->presents - last_presents;

            if (fe_sorted(&held, why)) {
                for (i = 0; i < FE_WHYS; i++) {
                    u32 w = why[i];

                    why[i] = (w - last_why[i]) * 10 / pictures;
                    last_why[i] = w;
                }
                OSReport("heartbeat %u: far parts last: %u a picture; ended, in ten pictures, by clear %u, no box %u, view %u, stream %u, "
                         "effect %u, near %u, full %u, pause %u, other %u\n", n, (held - last_held) / pictures, why[0], why[1], why[2],
                         why[3], why[4], why[5], why[6], why[7], why[8]);
                last_held = held;
            }
        }
    }
    last_tev_setups = ps3_prof.tev_setups;
    last_tev_builds = ps3_prof.tev_builds;
    last_spu_jobs = ps3_prof.spu_jobs;
    last_spu_ppe = ps3_prof.spu_ppe;
    last_spu_waits = ps3_prof.spu_waits;
    last_spu_ticks = ps3_prof.spu_wait_ticks;
    last_tex_hashes = ps3_prof.tex_hashes;
    last_tex_evictions = ps3_prof.tex_evictions;
    last_tex_waits = ps3_prof.tex_waits;
    last_tex_failures = ps3_prof.tex_failures;
    last_indirect = ps3_prof.indirect_tevs;
    last_hits = ps3_prof.list_hits;
    last_builds = ps3_prof.list_builds;
    last_alphas = ps3_prof.alphas;
    last_known = ps3_prof.setups_known;
    last_kept = ps3_prof.setups_kept;
    last_runs = ps3_prof.list_runs;
    last_evictions = ps3_prof.list_evictions;
    last_now = now;
    last_draws = gs->draws;
    last_batchable = ps3_prof.batchable;
    last_batched = ps3_prof.batched;
    last_rsx = rs->rsx_draws;
    last_alpha = rs->dst_alpha_draws;
    last_dst_one = rs->dst_one_draws;
    for (i = 0; i < DEV_KINDS; i++) {
        last_kinds[i] = ps3_prof.rsx_kinds[i];
    }
    last_reuses = ps3_prof.state_reuses;
    last_reloads = ps3_prof.xf_reloads;
    last_vp = rs->vp_loads;
    last_uploads = rs->texture_uploads;
    last_presents = rs->presents;
    last_bytes = ps3_prof.upload_bytes;
}

// sdk_audio.c
void ps3_audio_stats(u32 out[6]);

// The audio program's command lists and AI periods a second.
// decomp/src/dol/adx/adx_tlk.c, where a program links it.
void ps3_adxt_state(s32 index, s32 out[5]) __attribute__((weak));

void ps3_audio_load(SpuLoad* out);

// Each SPU program's time at work since the last heartbeat, and its longest piece of work of the last second. Sound and
// vertices share an SPU; neither counts the other.
static void log_spus(u32 n)
{
    static const char* const names[] = { "sound", "vertices", "commands", "worker 0", "worker 1", "worker 2", "worker 3" };
    enum { SPUS = sizeof(names) / sizeof(names[0]) };
    static u32 last[SPUS];
    static uint64_t last_time;
    const uint64_t time = ps3_prof_now(), ticks = time - last_time;
    char line[256];
    int len = 0;
    u32 i;

    for (i = 0; i < SPUS; i++) {
        SpuLoad l = { 0, 0 };
        bool runs = true;

        if (i == 0) {
            ps3_audio_load(&l);
        } else {
            runs = i == 1 ? vx_load(&l) : i == 2 ? fe_load(&l) : dev_smooth_load(i - 3, &l) || tex_job_load(i - 3, &l);
        }
        if (runs && ticks != 0) {
            len += snprintf(line + len, sizeof(line) - len, "%s %s %u (%u)", len != 0 ? "," : "", names[i],
                            (u32) ((uint64_t) (l.busy - last[i]) * 1000 / ticks),
                            (u32) ((uint64_t) l.most * 1000000 / ps3_sys_timebase_freq()));
        }
        last[i] = l.busy;
    }
    if (last_time != 0) {
        static u32 last_parts[FE_PARTS], last_busy;
        u32 parts[FE_PARTS], busy;

        OSReport("heartbeat %u: SPUs, per mille at work (longest us):%s\n", n, line);
        if (fe_parts(parts, &busy) && ticks != 0) {
            u32 left = busy - last_busy, share[FE_PARTS];
            int k;

            for (k = 0; k < FE_PARTS; k++) {
                left -= parts[k] - last_parts[k];
                share[k] = (u32) ((uint64_t) (parts[k] - last_parts[k]) * 1000 / ticks);
                last_parts[k] = parts[k];
            }
            last_busy = busy;
            OSReport("heartbeat %u: commands' SPU, per mille: stream %u, tests %u, writes since %u, lists %u, registers sent %u, "
                     "the rest %d\n", n, share[FE_PART_STREAM], share[FE_PART_TEST], share[FE_PART_HOLDS], share[FE_PART_LIST],
                     share[FE_PART_SEND], (int) ((int64_t) (s32) left * 1000 / (int64_t) ticks));
        }
    }
    last_time = time;
}

static void log_audio(u32 n)
{
    static u32 last[6];
    u32 now[6];

    ps3_audio_stats(now);
    OSReport("heartbeat %u: audio: %u command lists, %u AI periods, %u silent, %u waits for a buffer a second, %u bad lists, %u overtaken\n",
             n, now[0] - last[0], now[1] - last[1], now[2] - last[2], now[4] - last[4], now[3], now[5]);
    memcpy(last, now, sizeof(last));
    if (ps3_adxt_state != NULL) {
        s32 i, a[5];

        for (i = 0; i < 16; i++) {
            ps3_adxt_state(i, a);
            if (a[0] == 1 && a[1] != 0) {
                OSReport("heartbeat %u: ADX player %d: state %d, stream %d, decoder %d, volume %d\n", n, i, a[1], a[2],
                         a[3], a[4]);
            }
        }
    }
}

// A main thread with no interrupt disable or retrace wait for five heartbeats, on no queue, has stopped (a long parse
// takes 2-3 s on the host): once per stop, the return addresses at its last OSDisableInterrupts, as the OSPanic stack.
static void log_main_stop(u32 n)
{
    static unsigned last_disables, last_waits, still;
    unsigned disables = ps3_diag.main_disables, waits = ps3_diag.retrace_waits;
    char line[160];
    int len, i;

    if (disables != last_disables || waits != last_waits || ps3_diag_at.main_sleep != NULL) {
        last_disables = disables;
        last_waits = waits;
        still = 0;
        return;
    }
    if (++still != 5) {
        return;
    }
    len = snprintf(line, sizeof(line), "heartbeat %u: main stopped after OSDisableInterrupts from", n);
    for (i = 0; i < PS3_MAIN_WHERE && ps3_diag_at.main_where[i] != NULL; i++) {
        len += snprintf(line + len, sizeof(line) - (size_t) len, " %08x", (u32) (uintptr_t) ps3_diag_at.main_where[i]);
    }
    OSReport("%s\n", line);
}

// The waits for a thread switch over 50 ms since the last line: music streams stop during one.
static void log_late(u32 n)
{
    static unsigned seen;
    unsigned count = ps3_late_count;

    for (; seen != count; seen++) {
        const Ps3Late* l = &ps3_late[seen % PS3_LATE_SITES];

        if (count - seen > PS3_LATE_SITES) {
            continue;
        }
        OSReport("heartbeat %u: no thread switch for %u us by thread %u: from %p %p %p %p %p to %p %p %p %p %p\n", n,
                 (u32) (l->ticks * 1000000 / ps3_sys_timebase_freq()), l->thread, l->before[1], l->before[2],
                 l->before[3], l->before[4], l->before[5], l->after[1], l->after[2], l->after[3], l->after[4], l->after[5]);
    }
}

// Once a second, apart from the interrupts: a log that stops means the process is gone, counts that stop
// name the part that is stuck (step 3 diagnostics).
static void heartbeat_main(void* arg)
{
    static PsMutex lock = PS_MUTEX_INIT;
    static PsCond cond = PS_COND_INIT;
    u32 n;

    ps_mutex_lock(&lock);
    for (n = 1;; n++) {
        static const char* const waits[] = { "nothing", "ring data", "a flip", "an RSX label" };
        const char* owner;
        char rsx[320];
        GpStats gs;
        GxRsxStats rs;

        ps_cond_timedwait(&cond, &lock, 1000000);
        owner = ps3_diag_at.intr_owner;
        gp_get_stats(&gs);
        gx_rsx_get_stats(&rs);
        OSReport("heartbeat %u: %u retraces; GP %u commands, %u draws; %u presents, %u dropped draws, "
                 "%u hidden, %u cut (%u shapes made)\n", n,
                 retrace_count, gs.commands, gs.draws, rs.presents, rs.dropped_draws, rs.hidden_draws, rs.cut_quads, rs.cut_made);
        if (rs.peeks != 0) {
            OSReport("heartbeat %u: %u depths read back, %06x to %06x\n", n, rs.peeks, rs.peek_min, rs.peek_max);
        }
        OSReport("heartbeat %u: main %u disables, %u retrace waits; %u alarms, %u pad reads, %u CARD calls; "
                 "DVD %u reads, %u callbacks; ARQ %u posts, %u callbacks\n",
                 n, ps3_diag.main_disables, ps3_diag.retrace_waits, ps3_diag.alarms, ps3_diag.pad_reads,
                 ps3_diag.card_calls, ps3_diag.dvd_reads, ps3_diag.dvd_callbacks, ps3_diag.arq_posts,
                 ps3_diag.arq_callbacks);
        dev_debug_state(rsx, sizeof(rsx));
        if (dev_debug_dump_stall()) {
            gx_rsx_check_programs();
        }
        OSReport("heartbeat %u: %u vblanks; GP waits for %s; producer waits for ring space %u; "
                 "interrupt lock: %s, at %s; %s; %u pads, buttons %#x\n",
                 n, ps3_diag.vblanks, waits[ps3_diag.gp_wait & 3], ps3_diag.ring_space_wait,
                 owner != NULL ? owner : "free", ps3_diag_at.intr_site != NULL ? ps3_diag_at.intr_site : "no handler",
                 rsx, ps3_diag.pads, ps3_diag.pad0_buttons);
        if (n % 30 == 5) {
            OSReport("heartbeat %u: %u MB were free after the start\n", n, ps3_free_mb);
        }
        log_profile(n, &gs, &rs);
        {
            const void* q = ps3_diag_at.main_sleep;
            const char* site = ps3_diag_at.gp_site;

            OSReport("heartbeat %u: GP at %s, opcode %#x, draw %u; main sleeps on %s %p\n", n,
                     site != NULL ? site : "start", ps3_diag.gp_op, ps3_diag.gp_draw,
                     q == NULL ? "nothing" : q == &retrace_queue ? "the retrace queue" : "the queue at", q);
        }
        log_audio(n);
        log_spus(n);
        // The scheduler switches threads only where the running one calls the OS (os/thread.c).
        OSReport("heartbeat %u: the longest wait for a thread switch so far: %u us\n", n,
                 (u32) (ps3_diag.switch_late_max * 1000000 / ps3_sys_timebase_freq()));
        log_late(n);
        ps3_late_log(n);
        ps3_thread_log_turns(n);
        log_main_stop(n);
        if (ps3_diag.main_calls != 0) {
            log_calltrace(n);
        }
    }
}

void VIInit(void)
{
    static bool done;

    if (done) {
        return;
    }
    done = true;
    OSInitThreadQueue(&retrace_queue);
    // GXInit writes to the GP ring, so the GP starts here, before it.
    if (!gx_rsx_init()) {
        OSPanic(__FILE__, __LINE__, "the RSX did not start\n");
    }
    gp_init(gx_rsx_backend(), GP_RING_SIZE);
    ps3_intr_set_handler(PS3_INTR_VI, retrace);
    dev_set_vblank(raise_retrace);
    ps_thread_start(heartbeat_main, NULL, "heartbeat");
}

VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback cb)
{
    BOOL enabled = OSDisableInterrupts();
    VIRetraceCallback old = pre_callback;

    pre_callback = cb;
    OSRestoreInterrupts(enabled);
    return old;
}

VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback cb)
{
    BOOL enabled = OSDisableInterrupts();
    VIRetraceCallback old = post_callback;

    post_callback = cb;
    OSRestoreInterrupts(enabled);
    return old;
}

void VIWaitForRetrace(void)
{
    ps3_diag.retrace_waits++;
    OSSleepThread(&retrace_queue);
}

// Shows the flushed picture and waits for its retrace, as VIWaitForRetrace does. A picture whose retrace has passed by now
// goes to the screen at once instead, still in time for the retrace after it, and the game begins the next one without a
// wait: a step that took a little too long costs that little, not a whole retrace. `since` is the retrace count at the
// start of the picture. One picture may still be on its way to the screen, but not two. This holds after a wait for the
// drawing too: the GP thread may have waited for a retrace itself, to get a free surface, and then each picture was ready just
// behind a retrace and the next one waited for the retrace after it: 30 pictures a second with little to do. Longer steps,
// which are loading, wait. So does one of CATCH_UP in a row without a wait, for threads that run only while the game sleeps.
#define CATCH_UP 30

// The RSX may end a picture after the retrace it was for. From then on each picture waits behind another one, and what the
// player does is seen a retrace later. The game then waits for one retrace more: the screen has a picture for it, so none is
// seen twice. Where the RSX is late all the time this would not last, so each time soon after another comes after twice as
// many pictures.
#define DRAIN_FIRST 8
#define DRAIN_LAST 1024

static bool drain_due(bool behind)
{
    static u32 pictures, since, behind_for, after = DRAIN_FIRST;

    pictures++;
    if (!behind) {
        behind_for = 0;
        if (pictures - since > 2 * DRAIN_LAST) {
            after = DRAIN_FIRST;
        }
        return false;
    }
    if (++behind_for < after) {
        return false;
    }
    after = pictures - since < 2 * after + 60 && after < DRAIN_LAST ? after * 2 : after;
    since = pictures;
    behind_for = 0;
    return true;
}

void ps3_vi_end_picture(u32 since, u32 interval)
{
    static u32 in_a_row;
    static uint64_t slept_before;
    bool late = false, on_time, drain;
    BOOL enabled = OSDisableInterrupts();
    const uint32_t flips = dev_flips_pending();
    u32 passed = retrace_count - since;
    const bool waited = ps3_prof.ticks[PROF_MAIN_SLEEP] - slept_before > ps3_sys_timebase_freq() / 1000;

    interval = interval == 0 ? 1 : interval;
    on_time = passed < interval;
    // Before its retrace, the picture before this one is still to come; behind it, none should be.
    drain = drain_due(flips > (on_time ? 1 : 0));
    if (!on_time && passed <= interval + 1) {
        ps3_prof.late_waited += waited;
        ps3_prof.late_flips[flips < 2 ? flips : 2]++;
        late = flips < 2 && !drain && (waited || in_a_row < CATCH_UP);
    }
    if (late) {
        in_a_row = waited ? 0 : in_a_row + 1;
        ps3_prof.catch_ups++;
        flush_pending = false;
        if (!black && next_buffer != NULL) {
            gp_post_present(OSCachedToPhysical(next_buffer));
        }
    } else {
        in_a_row = 0;
        flush_pending = false;
        if (drain && on_time) {
            VIWaitForRetrace();
        }
        flush_pending = true;
        VIWaitForRetrace();
    }
    ps3_prof.drains += drain;
    slept_before = ps3_prof.ticks[PROF_MAIN_SLEEP];
    OSRestoreInterrupts(enabled);
}

void ps3_vi_show_again(void)
{
    BOOL enabled = OSDisableInterrupts();

    if (!black && next_buffer != NULL && !flush_pending) {
        gp_post_present(OSCachedToPhysical(next_buffer));
    }
    OSRestoreInterrupts(enabled);
}

// The RSX output mode is the XMB's; the backend scales the frame buffer to it.
void VIConfigure(const GXRenderModeObj* rm) {}

void VIFlush(void)
{
    BOOL enabled = OSDisableInterrupts();

    flush_pending = true;
    OSRestoreInterrupts(enabled);
}

void VISetNextFrameBuffer(void* fb)
{
    BOOL enabled = OSDisableInterrupts();

    next_buffer = fb;
    OSRestoreInterrupts(enabled);
}

// Black keeps the last frame on the screen; no frame is shown before the game turns it off.
void VISetBlack(BOOL value)
{
    BOOL enabled = OSDisableInterrupts();

    black = value;
    OSRestoreInterrupts(enabled);
}

u32 VIGetRetraceCount(void)
{
    return retrace_count;
}

u32 VIGetNextField(void)
{
    return 0;
}

u32 VIGetTvFormat(void)
{
    return VI_NTSC;
}

// No component cable: the game does not offer progressive scan.
u32 VIGetDTVStatus(void)
{
    return 0;
}
