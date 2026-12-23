// Host test of os/module.c with the game's own loader (rel_loader.c, sound.c, relocation.c) and every module file of the
// user's disc: module_test <image>. Also the boot picture that dvd/dvd.c reads from main.dol.
#include "../dvd/dvd.h"
#include "../os/intr.h"
#include "gekko.h"
#include "test_host.h"

extern s16 lbl_1_bss_960;  // the mode that rel_loader_load loads
void rel_loader_load(void);
void rel_loader_unload(void);
void fn_1_A5AA0(const char* path, void* handle);
void rel_unlink_module(void* handle);

// The game's files and heap, over the real disc layer.
static DVDFileInfo open_file;
static u32 heap[(2 << 20) / 4] __attribute__((aligned(32)));
volatile int __OSCurrHeap;
static u32 heap_used;
static int allocated;
static char log_text[1024];

BOOL fn_80006B70(const char* path, void* file)
{
    return DVDOpen(path, &open_file);
}

u32 fn_80006DE8(void* file)
{
    return open_file.length;
}

s32 fn_80006D1C(void* file, u32 to, s32 size, u32 offset)
{
    return DVDReadPrio(&open_file, (void*) (uintptr_t) to, size, (s32) offset, 2);
}

void fn_80006CE4(void* file)
{
    DVDClose(&open_file);
}

// The block that the game gives OSLink for the variables, as sound.c places it: behind the part of the module that stays,
// or of its own. The SDK clears it; junk goes there first.
#define LINE_FILE 0x48
#define LINE_VARIABLES 0x58
static u32* header;
static u8* own_block;

static u8* variables_block(void)
{
    return own_block != NULL ? own_block : (u8*) (((uintptr_t) header + header[0x48 / 4] + 31) & ~(uintptr_t) 31);
}

s32 fn_80009CD4(void* p, u32 size, const char* file, u32 line)
{
    CHECK((u8*) p + size <= (u8*) heap + sizeof(heap));
    if (size & 0x20) {
        memset(variables_block(), 0xA5, header[0x20 / 4]);
    }
    return size & 0x20;  // both ways: with and without room for the variables behind the module
}

s32 __wrap_fn_1_451C(void)
{
    CHECK(allocated == 0);
    return 0;
}

void* __wrap_fn_1_45D0(int which, u32 size, const char* file, int line)
{
    void* p = (u8*) heap + heap_used;

    heap_used += (size + 31) & ~31u;
    CHECK(heap_used <= sizeof(heap));
    allocated++;
    if (line == LINE_FILE) {
        header = p;
        own_block = NULL;
    } else {
        CHECK(line == LINE_VARIABLES);
        own_block = p;
        memset(p, 0xA5, size);
    }
    return p;
}

void __wrap_fn_1_46B4(int which, void* p, const char* file, int line)
{
    CHECK((u8*) p >= (u8*) heap && (u8*) p < (u8*) heap + sizeof(heap));
    if (--allocated == 0) {
        heap_used = 0;
    }
}

// Each entry point writes its name, then checks that its variables are fresh and spoils them.
#define MODULES(X) \
    X(customize) X(option) X(movie) X(story) X(title) X(car_colchg) X(sel) X(movie_module) X(replay) X(pilotpoint) X(winning) \
    X(profile) X(interview)

static void enter(const char* name, u8* data, u8* data_end, u8* bss, u8* bss_end)
{
    static struct Known {
        const char* name;
        u32 sum;
    } known[16];
    u32 sum = 0;
    u8 *p, *block;
    int i;

    strcat(log_text, name);
    strcat(log_text, " in, ");
    for (p = data; p < data_end; p++) {
        sum = sum * 31 + *p;
        *p = ~*p;
    }
    for (p = bss; p < bss_end && *p == 0; p++) {
    }
    if (p != bss_end) {
        printf("%s: variables not cleared\n", name);
        failures++;
    }
    block = variables_block();
    for (p = block; p < block + header[0x20 / 4] && *p == 0; p++) {
    }
    if (p != block + header[0x20 / 4]) {
        printf("%s: the game's block for the variables is not cleared\n", name);
        failures++;
    }
    if (bss != bss_end) {
        memset(bss, 0xA5, (size_t) (bss_end - bss));
    }
    for (i = 0; known[i].name != NULL && strcmp(known[i].name, name) != 0; i++) {
    }
    if (known[i].name == NULL) {
        known[i].name = name;
        known[i].sum = sum;
        printf("%s: %u bytes of .data, %u of .bss\n", name, (u32) (data_end - data), (u32) (bss_end - bss));
        CHECK(bss != bss_end);
    }
    if (known[i].sum != sum) {
        printf("%s: .data is not as at first\n", name);
        failures++;
    }
}

static u32 movie_handle[2];

#define WRAP(name)                                                                                                       \
    extern u8 __start_mod_##name##_data[] __attribute__((weak)), __stop_mod_##name##_data[] __attribute__((weak));       \
    extern u8 __start_mod_##name##_bss[] __attribute__((weak)), __stop_mod_##name##_bss[] __attribute__((weak));         \
    void __wrap_##name##_prolog(void)                                                                                    \
    {                                                                                                                    \
        enter(#name, __start_mod_##name##_data, __stop_mod_##name##_data, __start_mod_##name##_bss,                      \
              __stop_mod_##name##_bss);                                                                                  \
        if (strcmp(#name, "movie") == 0) {                                                                               \
            fn_1_A5AA0("fze.movie_module.rel", movie_handle);                                                            \
        }                                                                                                                \
    }                                                                                                                    \
    void __wrap_##name##_epilog(void)                                                                                    \
    {                                                                                                                    \
        strcat(log_text, #name " out, ");                                                                                \
        if (strcmp(#name, "movie") == 0) {                                                                               \
            rel_unlink_module(movie_handle);                                                                             \
        }                                                                                                                \
    }
MODULES(WRAP)

int main(int argc, char** argv)
{
    // rel_loader.c's modes: the name in the file's name.
    static const struct {
        s16 mode;
        const char* log;
    } modes[] = {
        {1, "sel in, sel out, "},
        {3, "option in, option out, "},
        {5, "customize in, customize out, "},
        {6, "car_colchg in, car_colchg out, "},
        {8, "movie in, movie_module in, movie out, movie_module out, "},
        {9, "story in, story out, "},
        {10, "title in, title out, "},
        {12, "replay in, replay out, "},
        {13, "pilotpoint in, pilotpoint out, "},
        {14, "winning in, winning out, "},
        {15, "profile in, profile out, "},
        {16, "interview in, interview out, "},
    };
    static u8 picture[0x8C000];
    u32 i, round, sum = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ps3_intr_init();
    if (argc < 2 || !ps3_dvd_mount(argv[1]) || gekko_load(argv[1]) != 0) {
        return 2;
    }
    DVDInit();
    for (round = 0; round < 3; round++) {
        for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
            log_text[0] = '\0';
            lbl_1_bss_960 = modes[i].mode;
            rel_loader_load();
            rel_loader_unload();
            if (strcmp(log_text, modes[i].log) != 0) {
                printf("mode %d: %s\n", modes[i].mode, log_text);
                failures++;
            }
            CHECK(allocated == 0);
        }
    }

    // gekko.c is another reader of main.dol.
    CHECK(ps3_dvd_read_dol(0x80095EC0, picture, sizeof(picture)));
    CHECK(memcmp(picture, (void*) 0x80095EC0ul, sizeof(picture)) == 0);
    for (i = 0; i < sizeof(picture); i++) {
        sum += picture[i];
    }
    CHECK(sum != 0);
    CHECK(!ps3_dvd_read_dol(0x81000000, picture, 32) && picture[0] == 0);
    printf("modules: 12 modes, each loaded 3 times\n");
    finish();
}
