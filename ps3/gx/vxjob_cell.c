// The GX programs' SPU threads through PSL1GHT, as the audio program's (audio_cell.c). No SDK header here.
#include <stdbool.h>
#include <stdint.h>

#include <lv2/spu.h>
#include <sys/spu.h>
#include <sys/systime.h>

#include "fe_shared.h"
#include "jpeg_shared.h"
#include "smooth_shared.h"
#include "tex_shared.h"
#include "vx_shared.h"

void OSReport(char* fmt, ...);
bool vx_start(VxShared* shared);
bool fe_start(FeShared* shared);
bool jpeg_start(JpegShared* shared);
bool smooth_start(SmoothShared* shared);
void smooth_stop(void);
bool tex_start(TexShared* shared);
bool tex_runs(void);
bool tex_works(void);

// The Makefile names the embedded SPU ELFs after their files.
extern const u8 vx_spu_elf[];
extern const u8 fe_spu_elf[];
extern const u8 tex_spu_elf[];
extern const u8 smooth_spu_elf[];

typedef struct Program {
    sysSpuImage image;
    bool imported;
    sys_spu_group_t group;
    sys_spu_thread_t thread;
} Program;

static bool start(Program* p, const char* name, const u8* elf, void* shared, u32 number)
{
    sysSpuThreadGroupAttribute gattr;
    sysSpuThreadAttribute tattr;
    sysSpuThreadArgument arg;
    s32 r;

    // Atomic commands and lines of 128 bytes go wrong without a word.
    if (((uintptr_t) shared & 127) != 0) {
        OSReport("%s: the shared block at %p is not aligned\n", name, shared);
        return false;
    }
    // Several SPU users share one process; an error here only means it is set up already.
    sysSpuInitialize(6, 0);
    r = p->imported ? 0 : sysSpuImageImport(&p->image, elf, SPU_IMAGE_PROTECT);
    if (r != 0) {
        OSReport("%s: sysSpuImageImport failed (%08x)\n", name, (u32) r);
        return false;
    }
    p->imported = true;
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

// A game has six SPUs: sound and vertices share one, commands have one. The other four are workers with one of two programs, as both
// do not fit in at once: antialiasing while it is on, else textures. The start line's video is one worker's, with either.
static Program smooth_programs[SMOOTH_WORKERS], tex_programs[TEX_WORKERS];
static JpegShared* jpeg_shared;
static SmoothShared* smooth_shared; // while its workers run
static TexShared* tex_shared;
static u32 tex_count; // the workers that run
static char busy; // the game's thread starts the one, the RSX's the others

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

static void join(Program* p, u32 n)
{
    u32 i, cause, status;

    for (i = 0; i < n; i++) {
        sysSpuThreadGroupJoin(p[i].group, &cause, &status);
        sysSpuThreadGroupDestroy(p[i].group);
    }
}

static void tex_begin(void)
{
    __atomic_store_n(&tex_shared->leave, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&tex_shared->jpeg, (u32) (uintptr_t) jpeg_shared, __ATOMIC_RELEASE);
    for (tex_count = 0; tex_count < TEX_WORKERS; tex_count++) {
        if (!start(&tex_programs[tex_count], "tex_spu", tex_spu_elf, tex_shared, tex_count)) {
            // Those that run do its work too.
            break;
        }
    }
}

bool tex_start(TexShared* shared)
{
    enter();
    tex_shared = shared;
    tex_begin();
    leave();
    return tex_count != 0;
}

bool tex_runs(void)
{
    return tex_count != 0;
}

bool tex_works(void)
{
    return tex_count != 0;
}

bool jpeg_start(JpegShared* shared)
{
    bool ok = true;

    enter();
    jpeg_shared = shared;
    if (smooth_shared != NULL) {
        __atomic_store_n(&smooth_shared->jpeg, (u32) (uintptr_t) shared, __ATOMIC_RELEASE);
    } else if (tex_count != 0) {
        __atomic_store_n(&tex_shared->jpeg, (u32) (uintptr_t) shared, __ATOMIC_RELEASE);
    } else {
        ok = false;
    }
    leave();
    return ok;
}

bool smooth_start(SmoothShared* shared)
{
    u32 i;

    enter();
    if (tex_count != 0) {
        // They end after what they are at. A picture of the video that is asked for then waits for the other program.
        __atomic_store_n(&tex_shared->leave, 1, __ATOMIC_RELEASE);
        join(tex_programs, tex_count);
        tex_count = 0;
    }
    shared->jpeg = (u32) (uintptr_t) jpeg_shared;
    shared->workers = SMOOTH_WORKERS;
    __asm__ volatile("sync" ::: "memory");
    for (i = 0; i < SMOOTH_WORKERS; i++) {
        if (!start(&smooth_programs[i], "smooth_spu", smooth_spu_elf, shared, i)) {
            shared->workers = i;
            break;
        }
    }
    if (i > 0) {
        smooth_shared = shared;
    } else if (tex_shared != NULL) {
        tex_begin();
    }
    leave();
    return i > 0;
}

// Its last picture is done.
void smooth_stop(void)
{
    u32 n;

    enter();
    n = smooth_shared->workers;
    __atomic_store_n(&smooth_shared->workers, 0, __ATOMIC_RELEASE);
    join(smooth_programs, n);
    smooth_shared = NULL;
    if (tex_shared != NULL) {
        tex_begin();
    }
    leave();
}
