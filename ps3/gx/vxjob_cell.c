// The GX programs' SPU threads through PSL1GHT, as the audio program's (audio_cell.c). No SDK header here.
#include <stdbool.h>
#include <stdint.h>

#include <lv2/spu.h>
#include <sys/spu.h>

#include "fe_shared.h"
#include "jpeg_shared.h"
#include "vx_shared.h"

void OSReport(char* fmt, ...);
bool vx_start(VxShared* shared);
bool fe_start(FeShared* shared);
bool jpeg_start(JpegShared* shared);

// The Makefile names the embedded SPU ELFs after their files.
extern const u8 vx_spu_elf[];
extern const u8 fe_spu_elf[];
extern const u8 jpeg_spu_elf[];

typedef struct Program {
    sysSpuImage image;
    sys_spu_group_t group;
    sys_spu_thread_t thread;
} Program;

static bool start(Program* p, const char* name, const u8* elf, void* shared)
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
    arg.arg0 = (u64) (uintptr_t) shared;
    r = r != 0 ? r : sysSpuThreadInitialize(&p->thread, p->group, 0, &p->image, &tattr, &arg);
    r = r != 0 ? r : sysSpuThreadGroupStart(p->group);
    if (r != 0) {
        OSReport("%s: SPU setup failed (%08x)\n", name, (u32) r);
        return false;
    }
    return true;
}

bool vx_start(VxShared* shared)
{
    static Program p;

    return start(&p, "vx_spu", vx_spu_elf, shared);
}

bool fe_start(FeShared* shared)
{
    static Program p;

    return start(&p, "fe_spu", fe_spu_elf, shared);
}

bool jpeg_start(JpegShared* shared)
{
    static Program p;

    return start(&p, "jpeg_spu", jpeg_spu_elf, shared);
}
