// The SDK's module calls (OSLink.c). The game's 15 RELs are part of this program, so there is no code to load or relocate.
// The game still reads each module's file from the disc and calls OSLink; this finds the module by the number in the file's
// header, gives it fresh variables, and puts its entry points in the header, where the game takes them from.
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <ps3_dolphin.h>

// The header's words: see OSModuleHeader, whose pointers would have 8 bytes here.
#define HEADER_ID 0
#define HEADER_BSS_SIZE (0x20 / 4)
#define HEADER_PROLOG (0x34 / 4)
#define HEADER_EPILOG (0x38 / 4)

// Modules by number, except the main one (1), which stays, and the loader of its encrypted file (18), which is not needed.
#define MODULES(X)    \
    X(3, customize)   \
    X(4, option)      \
    X(5, movie)       \
    X(7, story)       \
    X(8, title)       \
    X(9, car_colchg)  \
    X(10, sel)        \
    X(12, movie_module) \
    X(13, replay)     \
    X(14, pilotpoint) \
    X(15, winning)    \
    X(16, profile)    \
    X(17, interview)

// ps3/Makefile names the entry points after the module. tools/layout.py gives each module's variables sections of their own, whose
// start and end the linker defines.
#define DECLARE(id, name)                                                            \
    void name##_prolog(void);                                                        \
    void name##_epilog(void);                                                        \
    extern u8 __start_mod_##name##_data[] __attribute__((weak));                     \
    extern u8 __stop_mod_##name##_data[] __attribute__((weak));                      \
    extern u8 __start_mod_##name##_bss[] __attribute__((weak));                      \
    extern u8 __stop_mod_##name##_bss[] __attribute__((weak));
MODULES(DECLARE)

typedef struct Module {
    u32 id;
    const char* name;
    void (*prolog)(void);
    void (*epilog)(void);
    u8 *data, *data_end, *bss, *bss_end;
    u8* first;  // the values that .data had before the module ran
    bool linked;
} Module;

#define ENTRY(id, name)                                                                                              \
    {id, #name, name##_prolog, name##_epilog, __start_mod_##name##_data, __stop_mod_##name##_data,                   \
     __start_mod_##name##_bss, __stop_mod_##name##_bss, NULL, false},
static Module modules[] = {MODULES(ENTRY)};

static Module* find(const u32* header)
{
    size_t i;

    for (i = 0; i < sizeof(modules) / sizeof(modules[0]); i++) {
        if (modules[i].id == header[HEADER_ID]) {
            return &modules[i];
        }
    }
    return NULL;
}

// On the GameCube the file brings the variables' first values, and the SDK clears the others.
static void reset_variables(Module* m)
{
    size_t size = (size_t) (m->data_end - m->data);

    if (size != 0 && m->first == NULL) {
        m->first = malloc(size);
        if (m->first == NULL) {
            OSPanic(__FILE__, __LINE__, "no memory for module %s\n", m->name);
        }
        memcpy(m->first, m->data, size);
    } else if (size != 0) {
        memcpy(m->data, m->first, size);
    }
    if (m->bss != NULL) {
        memset(m->bss, 0, (size_t) (m->bss_end - m->bss));
    }
}

BOOL OSLink(void* header, void* bss)
{
    u32* h = header;
    Module* m = find(h);

    if (m == NULL || m->linked) {
        OSPanic(__FILE__, __LINE__, "module %u is %s\n", h[HEADER_ID], m == NULL ? "not in this program" : "linked already");
        return FALSE;
    }
    reset_variables(m);
    // The variables are not in the game's block for them, but the SDK clears it, and the game relies on that: sel's first
    // picture reads the block, from before the table that it allocates next (fn_10_834, with no sub-mode set yet).
    if (bss != NULL) {
        memset(bss, 0, h[HEADER_BSS_SIZE]);
    }
    m->linked = true;
    h[HEADER_PROLOG] = (u32) (uintptr_t) m->prolog;
    h[HEADER_EPILOG] = (u32) (uintptr_t) m->epilog;
    return TRUE;
}

// The file's relocations can go after this; here nothing uses them.
BOOL OSLinkFixed(void* header, void* bss)
{
    return OSLink(header, bss);
}

BOOL OSUnlink(OSModuleInfo* header)
{
    Module* m = find((const u32*) header);

    if (m == NULL || !m->linked) {
        return FALSE;
    }
    m->linked = false;
    return TRUE;
}

// Names for the SDK's debugger.
void OSSetStringTable(void* table) {}
