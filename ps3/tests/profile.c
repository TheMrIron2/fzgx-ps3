// Writes what a host build with PROFILE_RECORD=1 counted (Makefile), as the .gcda files that GCC 13's -fprofile-use reads:
// ps3dev has no libgcov for 4-byte pointers. FZGX_HOST_PROFILE names the folder; tools/profile.py adds runs up.
#ifdef FZGX_PROFILE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// GCC 13's gcov-io.h and libgcov.h, with 4-byte pointers.
enum { COUNTERS = 8, TAG_FUNCTION = 0x01000000, TAG_COUNTERS = 0x01A10000 };

typedef struct Counter {
    uint32_t num;
    int64_t* values;
} Counter;

typedef struct Function {
    const struct Info* key;
    uint32_t ident, lineno_checksum, cfg_checksum;
    Counter counters[];
} Function;

typedef struct Info {
    uint32_t version;
    struct Info* next;
    uint32_t stamp, checksum;
    const char* filename;
    void* merge[COUNTERS];
    uint32_t n_functions;
    const Function* const* functions;
} Info;

extern const Info* const __start_gcov_info[];
extern const Info* const __stop_gcov_info[];

// Each file's counters merge only through here, never through the library's functions, which the counting code names.
void __gcov_merge_add(int64_t* values, uint32_t n) {}

static void word(FILE* f, uint32_t w)
{
    fwrite(&w, 4, 1, f);
}

void profile_write(void)
{
    const char* folder = getenv("FZGX_HOST_PROFILE");
    const Info* const* p;
    uint32_t files = 0, i, k;

    if (folder == NULL) {
        return;
    }
    for (p = __start_gcov_info; p < __stop_gcov_info; p++) {
        const Info* in = *p;
        char path[600], *c;
        int64_t most = 0;
        FILE* f;

        snprintf(path, sizeof(path), "%s/", folder);
        c = path + strlen(path);
        snprintf(c, sizeof(path) - (size_t) (c - path), "%s",
                 in->filename + (strncmp(in->filename, FZGX_PROFILE, strlen(FZGX_PROFILE)) == 0 ? strlen(FZGX_PROFILE) : 0));
        for (; *c != 0; c++) {
            *c = *c == '/' ? '#' : *c;
        }
        f = fopen(path, "wb");
        if (f == NULL) {
            continue;
        }
        for (i = 0; i < in->n_functions; i++) {
            const Function* fn = in->functions[i];

            for (k = 0; fn != NULL && fn->key == in && k < fn->counters[0].num; k++) {
                most = fn->counters[0].values[k] > most ? fn->counters[0].values[k] : most;
            }
        }
        word(f, 0x67636461); // "gcda"
        word(f, in->version);
        word(f, in->stamp);
        word(f, in->checksum);
        // The summary: the runs and the largest count.
        word(f, 0xA1000000);
        word(f, 8);
        word(f, 1);
        word(f, most > 0xFFFFFFFF ? 0xFFFFFFFF : (uint32_t) most);
        for (i = 0; i < in->n_functions; i++) {
            const Function* fn = in->functions[i];

            if (fn == NULL || fn->key != in) {
                continue;
            }
            word(f, TAG_FUNCTION);
            word(f, 12);
            word(f, fn->ident);
            word(f, fn->lineno_checksum);
            word(f, fn->cfg_checksum);
            word(f, TAG_COUNTERS);
            word(f, fn->counters[0].num * 8);
            for (k = 0; k < fn->counters[0].num; k++) {
                word(f, (uint32_t) fn->counters[0].values[k]);
                word(f, (uint32_t) (fn->counters[0].values[k] >> 32));
            }
        }
        word(f, 0);
        fclose(f);
        files++;
    }
    printf("profile: %u files\n", files);
}
#endif
