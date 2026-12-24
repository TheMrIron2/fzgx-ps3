// The GX programs' SPU threads through PSL1GHT, as the audio program's (audio_cell.c). No SDK header here.
#include <stdbool.h>
#include <stdint.h>

#include <lv2/spu.h>
#include <sys/spu.h>
#include <sys/systime.h>

#include "fe_shared.h"
#include "jpeg_shared.h"
#include "smooth_shared.h"
#include "vx_shared.h"

void OSReport(char* fmt, ...);
bool vx_start(VxShared* shared);
bool fe_start(FeShared* shared);
bool jpeg_start(JpegShared* shared);
bool smooth_start(SmoothShared* shared);

// The Makefile names the embedded SPU ELFs after their files.
extern const u8 vx_spu_elf[];
extern const u8 fe_spu_elf[];
extern const u8 jpeg_spu_elf[];
extern const u8 smooth_spu_elf[];

typedef struct Program {
    sysSpuImage image;
    sys_spu_group_t group;
    sys_spu_thread_t thread;
} Program;

static bool start(Program* p, const char* name, const u8* elf, void* shared, u32 number)
{
    sysSpuThreadGroupAttribute gattr;
    sysSpuThreadAttribute tattr;
    sysSpuThreadArgument arg;
    s32 r;

    // Several SPU users share one process; an error here only means it is set up already.
    sysSpuInitialize(6, 0);
    r = sysSpuImageImport(&p->image, elf, SPU_IMAGE_PROTECT);
    if (r != 0) {
        OSReport("%s: sysSpuImageImport failed (%08x)\n", name, (u32) r);
        return false;
    }
    sysSpuThreadGroupAttributeInitialize(gattr);
    sysSpuThreadGroupAttributeName(gattr, name);
    r = sysSpuThreadGroupCreate(&p->group, 1, 100, &gattr);
    sysSpuThreadAttributeInitialize(tattr);
    sysSpuThreadAttributeName(tattr, name);
    sysSpuThreadArgumentInitialize(arg);
    arg.arg0 = (u64) number << 32 | (u32) (uintptr_t) shared;
    r = r != 0 ? r : sysSpuThreadInitialize(&p->thread, p->group, 0, &p->image, &tattr, &arg);
    r = r != 0 ? r : sysSpuThreadGroupStart(p->group);
    if (r != 0) {
        OSReport("%s: SPU setup failed (%08x)\n", name, (u32) r);
        return false;
    }
    return true;
}

bool ps3_audio_vertices(u32 ea);

bool vx_start(VxShared* shared)
{
    static Program p;

    // It is little work, and most of the audio program's time is waiting. Alone only when there is no sound.
    if (ps3_audio_vertices((u32) (uintptr_t) shared)) {
        return true;
    }
    return start(&p, "vx_spu", vx_spu_elf, shared, 0);
}

bool fe_start(FeShared* shared)
{
    static Program p;

    return start(&p, "fe_spu", fe_spu_elf, shared, 0);
}

// A game has six SPUs: sound and vertices share one, commands have one, and antialiasing the other four. The start line's video
// has one of those until antialiasing begins; from then on its last worker decodes the video's pictures too.
static Program jpeg_program, smooth_programs[SMOOTH_WORKERS];
static JpegShared* jpeg_shared;
static SmoothShared* smooth_shared;
static bool jpeg_runs;
static char busy; // the game's thread starts the one, the RSX's the other

static void enter(void)
{
    while (__atomic_test_and_set(&busy, __ATOMIC_ACQUIRE)) {
        sysUsleep(100);
    }
}

static void leave(void)
{
    __atomic_clear(&busy, __ATOMIC_RELEASE);
}

bool jpeg_start(JpegShared* shared)
{
    bool ok = true;

    enter();
    jpeg_shared = shared;
    if (smooth_shared != NULL) {
        __atomic_store_n(&smooth_shared->jpeg, (u32) (uintptr_t) shared, __ATOMIC_RELEASE);
    } else {
        ok = jpeg_runs = start(&jpeg_program, "jpeg_spu", jpeg_spu_elf, shared, 0);
    }
    leave();
    return ok;
}

bool smooth_start(SmoothShared* shared)
{
    u32 i, cause, status;

    enter();
    if (jpeg_runs) {
        // It ends after the picture it is at. What is asked for then waits for the worker.
        __atomic_store_n(&jpeg_shared->leave, 1, __ATOMIC_RELEASE);
        sysSpuThreadGroupJoin(jpeg_program.group, &cause, &status);
        sysSpuThreadGroupDestroy(jpeg_program.group);
        jpeg_runs = false;
    }
    shared->jpeg = (u32) (uintptr_t) jpeg_shared;
    shared->workers = SMOOTH_WORKERS;
    __asm__ volatile("sync" ::: "memory");
    for (i = 0; i < SMOOTH_WORKERS; i++) {
        if (!start(&smooth_programs[i], "smooth_spu", smooth_spu_elf, shared, i)) {
            // Those that run do its work too.
            shared->workers = i;
            break;
        }
    }
    if (i > 0) {
        smooth_shared = shared;
    }
    leave();
    return i > 0;
}
