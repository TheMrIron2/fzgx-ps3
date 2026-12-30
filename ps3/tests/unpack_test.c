// dvd/unpack.c beside the original's decoder (som_decode_lzss_mem): on data of its own, and on each .lz file of the user's
// disc, in one piece and in pieces. Then dvd/early.c on the disc's files, some written over while it works on them.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../audio/aram.h"
#include "../dvd/early.h"
#include "../os/copy.h"
#include "../os/load_time.h"
#include "../dvd/unpack.h"

static int errors, files, kept_files;
static double seconds[2];
static uint64_t bytes;

static uint32_t le32(const uint8_t* p)
{
    return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0];
}

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

static uint32_t rnd(void)
{
    static uint32_t x = 2463534242u;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static uint32_t original(const uint8_t* p, uint32_t packed, uint8_t* out)
{
    static uint8_t window[4096];
    const uint8_t* end = p + packed;
    uint8_t* dst = out;
    uint32_t flags = 0, r = 4096 - 18, i, j, k;

    memset(window, 0, sizeof(window));
    for (;;) {
        if (((flags >>= 1) & 0x100) == 0) {
            if (p >= end) {
                break;
            }
            flags = *p++ | 0xFF00;
        }
        if (p >= end) {
            break;
        }
        if (flags & 1) {
            *dst++ = window[r++] = *p++;
            r &= 4095;
        } else {
            i = *p++;
            if (p >= end) {
                break;
            }
            j = *p++;
            i |= (j & 0xF0) << 4;
            for (k = 0; k < (j & 0xF) + 3; k++) {
                *dst++ = window[r++] = window[(i + k) & 4095];
                r &= 4095;
            }
        }
    }
    return (uint32_t) (dst - out);
}

static uint8_t aram[PS3_ARAM_SIZE] __attribute__((aligned(128)));
void (*ps3_aram_written)(uint32_t at, uint32_t size);
volatile _Bool ps3_thread_hint;
static uint32_t taken, not_taken;

const uint8_t* ps3_aram(void)
{
    return aram;
}

void ps3_thread_spin(void) {}

unsigned long long ps3_load_now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000ull + (unsigned long long) t.tv_nsec / 1000;
}

unsigned ps3_load_us(unsigned long long began)
{
    return (unsigned) (ps3_load_now() - began);
}

void ps3_load_unpack_since(unsigned long long began)
{
    (void) began;
}

static void load(uint32_t at, const uint8_t* file, uint32_t size)
{
    if (ps3_aram_written != NULL) {
        ps3_aram_written(at, size);
    }
    memcpy(aram + at, file, size);
    ps3_early_file(at, size, 0);
}

// The file as preloaded and opened: at once, soon or much later; again; and after another one took its place.
static void check_early(const char* name, const uint8_t* file, uint32_t size)
{
    static uint8_t want[16 << 20], got[(16 << 20) + 256] __attribute__((aligned(128)));
    static uint32_t at;
    uint32_t made = original(file + 8, le32(file), want), n, pass, off = 32 * (rnd() % 4), other;

    if (made > sizeof(want) || size > 8 << 20) {
        return;
    }
    at = at + size + 64 > PS3_ARAM_SIZE ? 0 : at;
    load(at, file, size);
    usleep(rnd() % 3 * (rnd() % 20000));
    for (pass = 0; pass < 3; pass++) {
        memset(got, 0xA5, off + made + 64);
        n = ps3_early_take(at, size, got + off);
        taken += n != 0;
        not_taken += n == 0;
        if (n != 0 && (pass == 2 || n != made || memcmp(got + off, want, made) != 0)) {
            printf("%s: early, pass %u: %u bytes, not %u, or others\n", name, pass, n, made);
            errors++;
        }
        for (other = 0; other < 64 && got[off + made + other] == 0xA5; other++) {
        }
        if (other != 64 || (off != 0 && got[off - 1] != 0xA5)) {
            printf("%s: early writes outside\n", name);
            errors++;
        }
        if (pass == 1) {
            // Half the time while it is worked on again.
            if (rnd() & 1) {
                load(at, file, size);
                usleep(rnd() % 2000);
            }
            ps3_aram_written(at + size / 2, 1);
        }
    }
    at = (at + size + 31) & ~31u;
}

// One that stays, whatever is loaded meanwhile.
static void check_kept(const char* name, const uint8_t* file, uint32_t size, uint32_t disc)
{
    static uint8_t want[16 << 20], got[16 << 20] __attribute__((aligned(128)));
    uint32_t made = original(file + 8, le32(file), want), i, n;

    ps3_early_keep(disc, file, size);
    for (i = 0; i < 400 && ps3_early_take_kept(disc, size, got) == 0; i++) {
        usleep(1000);
    }
    for (i = 0; i < 3; i++) {
        ps3_aram_written(0, PS3_ARAM_SIZE);
        memset(got, 0xA5, made);
        n = ps3_early_take_kept(disc, size, got);
        if (n != made || memcmp(got, want, made) != 0 || ps3_early_take(disc, (size + 31) & ~31u, got) != 0) {
            printf("%s: kept: %u bytes, not %u, or others\n", name, n, made);
            errors++;
        }
    }
    // Read into ARAM, it is there at once, until something else is written there.
    if (size <= 4 << 20) {
        ps3_aram_written(64, size);
        memcpy((uint8_t*) ps3_aram() + 64, file, size);
        ps3_early_file(64, size, disc);
        memset(got, 0xA5, made);
        n = ps3_early_take(64, size, got);
        ps3_aram_written(64, 32);
        if (n != made || memcmp(got, want, made) != 0 || ps3_early_take(64, size, got) != 0) {
            printf("%s: kept and in ARAM: %u bytes, not %u, or others\n", name, n, made);
            errors++;
        }
    }
}

static double now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

#define GUARD 64

// size: what the file says it unpacks to, or 0 for what the original makes of it.
static void check(const char* name, const uint8_t* packed, uint32_t n, uint32_t size)
{
    static uint8_t want[16 << 20], got[(16 << 20) + GUARD], part[70000 + 32];
    double t = now();
    uint32_t made = original(packed, n, want), at, piece, left, i;
    Unpack u;
    int pass;

    seconds[0] += now() - t;
    bytes += made;
    if (size != 0 && made != size) {
        printf("%s: unpacks to %u bytes, not %u\n", name, made, size);
        errors++;
    }
    for (pass = 0; pass < 2; pass++) {
        memset(got, 0xA5, made + GUARD);
        u.start = u.out = got;
        u.end = got + made;
        if (pass == 0) {
            t = now();
            ps3_unpack(&u, packed, packed + n, true);
            seconds[1] += now() - t;
        } else {
            for (at = left = 0; at < n; at += piece) {
                const uint8_t* rest;

                piece = 1 + rnd() % 70000;
                piece = piece < n - at ? piece : n - at;
                memcpy(part + 32, packed + at, piece);
                rest = ps3_unpack(&u, part + 32 - left, part + 32 + piece, at + piece == n);
                left = (uint32_t) (part + 32 + piece - rest);
                if (left > 16) {
                    printf("%s: %u bytes left\n", name, left);
                    errors++;
                    return;
                }
                memmove(part + 32 - left, rest, left);
            }
        }
        for (i = 0; i < GUARD && got[made + i] == 0xA5; i++) {
        }
        if (u.out != u.end || memcmp(want, got, made) != 0 || i != GUARD) {
            printf("%s: differs (%s)\n", name, pass == 0 ? "in one piece" : "in pieces");
            errors++;
        }
    }
    files++;
}

static void check_disc(const char* path)
{
    FILE* f = fopen(path, "rb");
    uint8_t head[8], *fst;
    uint32_t size, count, i;

    if (f == NULL || fseek(f, 0x424, SEEK_SET) != 0 || fread(head, 1, 8, f) != 8) {
        printf("cannot read the disc\n");
        errors++;
        return;
    }
    size = be32(head + 4);
    fst = calloc(1, size + 1);
    fseek(f, be32(head), SEEK_SET);
    size = (uint32_t) fread(fst, 1, size, f);
    count = be32(fst + 8);
    for (i = 1; i < count; i++) {
        const uint8_t* e = fst + i * 12;
        const char* name = (const char*) fst + count * 12 + (be32(e) & 0xFFFFFF);
        size_t len = strlen(name);
        uint8_t* data;

        size = be32(e + 8);
        if (e[0] != 0 || len < 3 || strcmp(name + len - 3, ".lz") != 0 || size < 8) {
            continue;
        }
        data = malloc(size);
        fseek(f, be32(e + 4), SEEK_SET);
        if (fread(data, 1, size, f) != size || le32(data) + 8 > size) {
            printf("%s: %u bytes, which hold %u\n", name, size, le32(data) + 8);
            errors++;
        } else {
            check(name, data + 8, le32(data), le32(data + 4));
            check_early(name, data, size);
            if (strncmp(name, "bmp_rac.", 8) == 0 || strncmp(name, "bmp_view.", 9) == 0) {
                uint8_t* whole = calloc(1, size + 32);

                memcpy(whole, data, size);
                check_kept(name, whole, size, be32(e + 4));
                kept_files++;
            }
        }
        free(data);
    }
    fclose(f);
    free(fst);
}

static void check_copy(void)
{
    static uint8_t from[5000], to[5000 + 256] __attribute__((aligned(128)));
    uint32_t i, k;

    for (i = 0; i < sizeof(from); i++) {
        from[i] = (uint8_t) rnd();
    }
    for (i = 0; i < 20000; i++) {
        const uint32_t s = rnd() % 200, d = rnd() % 200, n = rnd() % (sizeof(from) - 200);

        memset(to, 0x5A, sizeof(to));
        ps3_copy(to + d, from + s, n);
        for (k = 0; k < d && to[k] == 0x5A; k++) {
        }
        for (k += k == d ? n : 0; k >= d + n && k < sizeof(to) && to[k] == 0x5A; k++) {
        }
        if (k != sizeof(to) || memcmp(to + d, from + s, n) != 0) {
            printf("copy of %u bytes from %u to %u is wrong\n", n, s, d);
            errors++;
        }
    }
}

int main(int argc, char** argv)
{
    static uint8_t data[60000];
    int i;

    check_copy();
    for (i = 0; i < 300; i++) {
        uint32_t n = rnd() % (i < 100 ? 60 : sizeof(data)), k, few = rnd() % 4;

        for (k = 0; k < n; k++) { // few different bytes: short distances, and places before the start
            data[k] = (uint8_t) (few == 0 ? rnd() : rnd() % (few * 3));
        }
        check("made up", data, n, 0);
    }
    if (argc > 1) {
        files = 0;
        bytes = 0;
        seconds[0] = seconds[1] = 0;
        check_disc(argv[1]);
    }
    printf("early: %u taken, %u not\n", taken, not_taken);
    if (argc > 1 && (taken < not_taken / 2 || kept_files < 2)) {
        errors++;
    }
    printf("%d files, %llu bytes; the original's way %.2f s, this %.2f s\n%s: %d errors\n", files, (unsigned long long) bytes,
           seconds[0], seconds[1], errors == 0 ? "PASS" : "FAIL", errors);
    return errors != 0;
}
