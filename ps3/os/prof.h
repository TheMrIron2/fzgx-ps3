// Where the GP and main threads spend their time, in PPE time base ticks: the heartbeat logs each phase as a share
// of the second (step 3: the frame rate). Each counter has one writer. Plain C types: PSL1GHT sources include it.
#ifndef PS3_OS_PROF_H
#define PS3_OS_PROF_H

#include <stdint.h>

enum {
    PROF_GP_IDLE,    // GP waits for ring data
    PROF_GP_RSX,     // GP waits for an RSX label (finish, ring segment)
    PROF_GP_FLIP,    // GP waits for a free display buffer
    PROF_DRAW,       // the backend's GX draws, all of them
    PROF_DRAW_TEV,   // TEV config and fragment program lookup
    PROF_DRAW_XF,    // XF key and vertex program lookup
    PROF_DRAW_STATE, // raster state
    PROF_DRAW_VTX,   // vertex conversion into the ring
    PROF_DRAW_CONST, // vertex program constants
    PROF_DRAW_TEX,   // texture lookup, decode and upload
    PROF_VTX_FIND,   // of PROF_DRAW_VTX: the lookup of display lists, with the draws sent before them
    PROF_VTX_ALPHA,  // of PROF_DRAW_VTX: whether the draw's program gives an alpha of 1
    PROF_VTX_PROG,   // of PROF_DRAW_VTX: both programs, after that
    PROF_VTX_BIND,   // of PROF_DRAW_VTX: where a list's vertices are
    PROF_VTX_CUT,    // of PROF_DRAW_VTX: quads without their clear parts
    PROF_COPY,       // EFB copies
    PROF_PRESENT,    // presents, with their flip waits
    PROF_MAIN_SLEEP, // main thread in OSSleepThread (retraces, draw done)
    PROF_MAIN_RING,  // main thread waits for ring space
    PROF_MAIN_OTHER, // main thread ready, while a more urgent OSThread runs
    PROF_MAIN_LOCK,  // main thread waits for the interrupt lock: a handler runs
    PROF_RSX,        // the RSX works, while that is measured (dev_time)
    PROF_FILE_READ,  // main thread waits for a file (load_time.h)
    PROF_UNPACK,     // main thread unpacks one
    PROF_COUNT
};

typedef struct Ps3Prof {
    volatile uint64_t ticks[PROF_COUNT];
    // Draws with no CP, XF or BP write since the draw before, with the same VAT: one RSX draw could take both.
    volatile uint32_t batchable;
    // Answers for PROF_VTX_ALPHA that were worked out, not kept.
    volatile uint32_t alphas;
    // Draws that converted the changed XF constants.
    volatile uint32_t xf_reloads;
    // GX draws added to the open batch (backend.c), with no state work.
    volatile uint32_t batched;
    // Draws that kept the last draw's TEV config, vertex program and raster state (backend.c memo).
    volatile uint32_t state_reuses;
    // Draws set up as an earlier one with the same registers (backend.c, setup_replay), and setups kept for that.
    volatile uint32_t setups_known, setups_kept;
    // Layers that waited for a second one (backend.c, layer_waits), and those left out as it did not come.
    volatile uint32_t layers_waited, layers_lost;
    // Display lists drawn from the vertex cache, converted into it, and run as commands; entries evicted.
    volatile uint32_t list_hits, list_builds, list_runs, list_evictions;
    // Texture lookups that hashed the data: new, or written since the last hash.
    volatile uint32_t tex_hashes;
    // Cached textures freed to make room, those that waited for the RSX, and lookups that found no texture.
    volatile uint32_t tex_evictions, tex_waits, tex_failures;
    // TEV setups with indirect stages, which the backend does not draw.
    volatile uint32_t indirect_tevs;
    // TEV setups (a BP or XF change since the last), and those that built the config (a new TEV key).
    volatile uint32_t tev_setups, tev_builds;
    // Vertex and fragment programs made.
    volatile uint32_t program_builds;
    // Draws converted on the SPU (vxjob.c), those left to the PPE while it runs, and the GP's waits for it.
    volatile uint32_t spu_jobs, spu_ppe, spu_waits;
    volatile uint64_t spu_wait_ticks;
    volatile uint64_t upload_bytes;
    // PROF_RSX by what the RSX worked on, DEV_KIND_* (rsxdev.h).
    volatile uint64_t rsx_kinds[16];
    // Pictures that began without a wait for the retrace (ps3_vi_end_picture), and retraces that showed the picture before
    // them once more.
    volatile uint32_t catch_ups, repeats;
    volatile uint32_t drains; // retraces waited to be no picture behind (drain_due)
    // Of the pictures that ended one or two retraces late: those that waited for the RSX, and by the flips still to come.
    volatile uint32_t late_waited, late_flips[3];
} Ps3Prof;

extern Ps3Prof ps3_prof;

// The Cell can read a time base whose low word is 0 by error (Linux's CELL_TB_BUG): read it again then.
static inline uint64_t ps3_prof_now(void)
{
    uint64_t t;

    do {
        __asm__ volatile("mftb %0" : "=r"(t));
    } while ((uint32_t) t == 0);
    return t;
}

// Adds the time since *t to phase p, and moves *t on.
static inline void ps3_prof_lap(int p, uint64_t* t)
{
    uint64_t now = ps3_prof_now();

    ps3_prof.ticks[p] += now - *t;
    *t = now;
}

#endif
