// Host test of dvd/dvd.c on the user's disc: dvd_test <image or folder> < list, with "path size crc32" lines from
// tools/disclist.py, an independent reader.
#include "../dvd/dvd.h"
#include "../dvd/resident.h"

#include "../os/intr.h"
#include "../os/thread.h"
#include "test_host.h"

#define CHUNK 0x80000

typedef struct File {
    char path[256];
    u32 size, crc;
} File;

static File files[4096];
static int nfiles;
static u8 buf[32 << 20] __attribute__((aligned(32)));

static u32 crc_update(u32 crc, const u8* p, size_t n)
{
    static u32 table[256];
    u32 i, k;

    if (table[1] == 0) {
        for (i = 0; i < 256; i++) {
            u32 c = i;
            for (k = 0; k < 8; k++) {
                c = (c & 1) ? 0xEDB88320 ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
    }
    crc = ~crc;
    while (n-- != 0) {
        crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

static volatile int called, in_call;
static volatile s32 result;

static void on_read(s32 r, DVDFileInfo* file)
{
    CHECK(!in_call);
    called++;
    result = r;
}

static volatile int cancels;

static void on_cancel(s32 r, DVDCommandBlock* block)
{
    CHECK(r == 0);
    cancels++;
}

static volatile unsigned background;

// Less urgent than main: it runs only while main sleeps.
static void* count(void* arg)
{
    for (;;) {
        background++;
        OSYieldThread();
    }
    return NULL;
}

static bool wait_for(volatile int* v, int want)
{
    int i;

    for (i = 0; i < 20000 && *v < want; i++) {
        usleep(1000);
    }
    return *v >= want;
}

static void test_files(void)
{
    unsigned long long bytes = 0;
    int i;

    for (i = 0; i < nfiles; i++) {
        DVDFileInfo info;
        u32 off, crc = 0;

        CHECK(DVDOpen(files[i].path, &info));
        CHECK(info.length == files[i].size);
        for (off = 0; off < info.length; off += CHUNK) {
            u32 left = info.length - off, len = left < CHUNK ? (left + 31) & ~31u : CHUNK;

            if (i & 1) {
                called = 0;
                in_call = 1;
                // The GameCube never ran the callback before the call returned with interrupts off.
                OSDisableInterrupts();
                CHECK(DVDReadAsyncPrio(&info, buf, (s32) len, (s32) off, on_read, 2));
                in_call = 0;
                OSEnableInterrupts();
                CHECK(wait_for(&called, 1) && result == (s32) len);
            } else {
                CHECK(DVDReadPrio(&info, buf, (s32) len, (s32) off, 2) == (s32) len);
            }
            crc = crc_update(crc, buf, left < len ? left : len);
        }
        if (crc != files[i].crc) {
            printf("%s: CRC %08x, expected %08x\n", files[i].path, crc, files[i].crc);
            failures++;
        }
        bytes += info.length;
        DVDClose(&info);
    }
    printf("dvd: %d files, %llu MB read, %u background turns\n", nfiles, bytes >> 20, background);
}

static void test_paths(void)
{
    char dir[256], up[300];
    char* slash;
    DVDFileInfo info;
    s32 entry;
    int i;

    for (i = 0; i < nfiles && strchr(files[i].path + 1, '/') == NULL; i++) {
    }
    CHECK(i < nfiles);
    entry = DVDConvertPathToEntrynum(files[i].path);
    strcpy(dir, files[i].path);
    slash = strrchr(dir, '/');
    *slash = '\0';
    CHECK(DVDChangeDir(dir));
    CHECK(DVDConvertPathToEntrynum(slash + 1) == entry);
    snprintf(up, sizeof(up), "/.%.290s", files[i].path);
    CHECK(DVDConvertPathToEntrynum(up) == entry);
    CHECK(!DVDChangeDir(files[i].path) && DVDChangeDir("/"));
    CHECK(DVDConvertPathToEntrynum(files[i].path + 1) == entry);
    CHECK(!DVDOpen("/no such file", &info));
}

static void test_cancel(void)
{
    static DVDFileInfo big, queued;
    int i, best = 0;

    for (i = 0; i < nfiles; i++) {
        if (files[i].size > files[best].size && files[i].size < sizeof(buf)) {
            best = i;
        }
    }
    CHECK(DVDOpen(files[best].path, &big) && DVDOpen(files[best].path, &queued));

    // One read runs and one waits behind it; both cancelled, each callback once.
    called = 0;
    DVDReadAsyncPrio(&big, buf, (s32) (big.length & ~31u), 0, on_read, 2);
    DVDReadAsyncPrio(&queued, buf, (s32) (queued.length & ~31u), 0, on_read, 2);
    CHECK(DVDGetCommandBlockStatus(&queued.cb) == DVD_STATE_WAITING);
    CHECK(DVDCancel(&queued.cb) == 0);
    CHECK(DVDGetCommandBlockStatus(&queued.cb) == DVD_STATE_CANCELED && queued.cb.transferredSize == 0);
    DVDCancel(&big.cb);
    CHECK(called == 2);

    // Cancelled at once: cut short.
    called = 0;
    DVDReadAsyncPrio(&big, buf, (s32) (big.length & ~31u), 0, on_read, 2);
    CHECK(DVDCancelAsync(&big.cb, on_cancel) && wait_for(&cancels, 1));
    CHECK(called == 1 && result == DVD_RESULT_CANCELED && DVDGetTransferredSize(&big) < big.length);

    // Nothing to cancel: the callback comes at once, the state stays, and the file still reads.
    CHECK(DVDReadPrio(&big, buf, 32, 0, 2) == 32);
    DVDCancelAsync(&big.cb, on_cancel);
    CHECK(cancels == 2 && DVDGetCommandBlockStatus(&big.cb) == DVD_STATE_END);
}

// The files again once some of them stay in memory; and those, at any offset, against the image.
static void test_residents(const char* path)
{
    static const char* const names[] = { "/snd/normal_se/PACK2.bin", "/init/race.gma", "/init/sel.tpl", "/stage/COLI_COURSE14.lz", "/cam/livecam_14.bin" };
    static u8 want[8 << 20] __attribute__((aligned(32)));
    FILE* image = fopen(path, "rb");
    u32 last = 0, i, k;

    for (i = 0; i < 1000 && (last != ps3_resident_held() || last == 0 || i % 10 != 0); i++) {
        last = i % 10 == 0 ? ps3_resident_held() : last;
        usleep(50000);
    }
    printf("%u KB stay in memory\n", ps3_resident_held() >> 10);
    CHECK(ps3_resident_held() > 15 << 20);
    test_files();
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        DVDFileInfo file;

        CHECK(DVDOpen(names[i], &file));
        for (k = 0; k < 20; k++) {
            const u32 at = (u32) rand() % file.length & ~3u, n = k == 0 ? (file.length + 31) & ~31u : 32 * (1 + (u32) rand() % 64);
            const u32 from = k == 0 ? 0 : at;

            CHECK(ps3_resident_read(file.startAddr + from, want, 4));
            fseek(image, (long) (file.startAddr + from), SEEK_SET);
            CHECK(fread(want, 1, n, image) == n);
            CHECK(DVDReadPrio(&file, buf, (s32) n, (s32) from, 2) == (s32) n && memcmp(buf, want, n) == 0);
        }
        DVDClose(&file);
    }
    fclose(image);
}

// The pictures of a machine come when its archive is opened; those of the machines before it stay, up to AHEAD_FILES.
static void test_ahead(const char* path)
{
    static const char* const machines[] = { "bfalcon", "qmete", "gstar", "wcat", "rrock", "fsting", "gfox", "bfalcon" };
    static u8 want[AHEAD_BYTES] __attribute__((aligned(32)));
    FILE* image = fopen(path, "rb");
    DVDFileInfo file, old;
    char name[64];
    u32 i, k;

    CHECK(DVDOpen("/vehicle/bfalcon/bfalcon_cv1.tpl", &old));
    CHECK(!ps3_resident_read(old.startAddr, want, 32));
    for (i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
        snprintf(name, sizeof(name), "/vehicle/%s_p.arc.lz", machines[i]);
        CHECK(DVDOpen(name, &file));
        snprintf(name, sizeof(name), "/vehicle/%s/%s_cv3.tpl", machines[i], machines[i]);
        CHECK(DVDOpen(name, &file));
        for (k = 0; k < 400 && !ps3_resident_read(file.startAddr, buf, file.length); k++) {
            usleep(5000);
        }
        CHECK(k < 400);
        fseek(image, (long) file.startAddr, SEEK_SET);
        CHECK(fread(want, 1, file.length, image) == file.length && memcmp(buf, want, file.length) == 0);
        memset(buf, 0, file.length);
        CHECK(DVDReadPrio(&file, buf, (s32) ((file.length + 31) & ~31u), 0, 2) > 0 && memcmp(buf, want, file.length) == 0);
        // Six machines later the first is gone; asked for again, it is back.
        CHECK(ps3_resident_read(old.startAddr, buf, 32) == (i < AHEAD_FILES || i == 7));
    }
    fclose(image);
}

int main(int argc, char** argv)
{
    static OSThread thread;
    static u8 stack[4096];

    ps3_intr_init();
    if (argc < 2 || !ps3_dvd_mount(argv[1])) {
        return 2;
    }
    DVDInit();
    while (nfiles < 4096 &&
           scanf("%255s %u %x", files[nfiles].path, &files[nfiles].size, &files[nfiles].crc) == 3) {
        nfiles++;
    }
    CHECK(nfiles > 0);
    OSCreateThread(&thread, count, NULL, stack + sizeof(stack), sizeof(stack), 24, 1);
    OSResumeThread(&thread);
    test_files();
    CHECK(background > 0);
    test_paths();
    test_cancel();
    test_residents(argv[1]);
    test_ahead(argv[1]);
    finish();
}
