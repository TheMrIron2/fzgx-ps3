// The SDK's DVD functions over a disc image or an extracted disc on the HDD or a USB drive.
// A read thread does async reads; the callback waits for ps3_dvd_dispatch, as it waited for the DVD interrupt.
#include "dvd.h"

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <ps3_dolphin.h>

#include "../os/diag.h"
#include "../os/intr.h"
#include "../os/mem.h"
#include "../os/sync.h"
#include "../os/thread.h"
#include "../os/udplog.h"
#include "early.h"
#include "resident.h"

#ifndef PS3_APP_DIR
// The title ID of the game's package.
#define PS3_APP_DIR "/dev_hdd0/game/FZGX00001/USRDIR"
#endif

#define DISC_MAGIC 0xC2339F3D
#define HEADER_SIZE 0x440
#define FST_ENTRY_SIZE 12
#define CISO_HEADER_SIZE 0x8000
#define CISO_MAP_SIZE (CISO_HEADER_SIZE - 8)
#define CISO_UNUSED 0xFFFFFFFF
#define MAX_PENDING 32
#define MAX_SCAN_DEPTH 3
#define MAX_FST_DEPTH 32
#define PATH_SIZE 512
// Reads go in parts, so a cancel need not wait for a whole file and DVDGetTransferredSize moves.
#define READ_PART 0x40000
// The disc of the decompilation: F-Zero GX, USA.
#define GAME_ID "GFZE"
#define GAME_COMPANY "01"
#define GAME_VERSION 0

_Static_assert(sizeof(DVDDiskID) == 0x20, "DVDDiskID is the first 32 bytes of the disc header");

enum Source {
    SRC_NONE,
    SRC_IMAGE,
    SRC_CISO,
    SRC_FOLDER,
};

static struct {
    enum Source source;
    FILE* image;
    u32 ciso_block_size;
    u32* ciso_map;
    char root[PATH_SIZE];
    u8* fst;
    u32 fst_size;
    u32 entries;
    u32* parent;
    // Folder mode keeps the last file open: the reads come in parts.
    FILE* open_file;
    u32 open_entry;
    DVDDiskID id;
} disc;

// Serializes the file position of image and open_file between threads.
static PsMutex io_lock = PS_MUTEX_INIT;

// One read, from the call to its callback. Only DVDCancelAsync sets the last two, with interrupts disabled.
typedef struct Request {
    DVDFileInfo* file;
    void* addr;
    s32 length, offset;
    DVDCallback callback;
    volatile bool cancelled;
    DVDCBCallback cancel_callback;
} Request;

// Finished reads whose callbacks wait for the dispatch.
static struct {
    Request request;
    s32 result;
} pending[MAX_PENDING];
static u32 pending_head, pending_tail;
static void (*notify)(void);

// Async reads for the read thread. Read in the call, a callback chain kept the interrupt lock for a whole file.
static Request requests[MAX_PENDING];
static u32 req_head, req_tail;
static PsMutex req_lock = PS_MUTEX_INIT;
static PsCond req_cond = PS_COND_INIT;

// Threads that wait for a DVDReadPrio or DVDCancel.
static OSThreadQueue wait_queue;
// The directory that relative paths start from.
static u32 current_dir;

static u32 be32(const u8* p)
{
    return (u32) p[0] << 24 | (u32) p[1] << 16 | (u32) p[2] << 8 | p[3];
}

static u32 le32(const u8* p)
{
    return (u32) p[3] << 24 | (u32) p[2] << 16 | (u32) p[1] << 8 | p[0];
}

static bool is_wanted(const DVDDiskID* id, const char* want);

static const u8* entry_at(u32 i)
{
    return disc.fst + i * FST_ENTRY_SIZE;
}

static bool entry_is_dir(u32 i)
{
    return entry_at(i)[0] != 0;
}

static const char* entry_name(u32 i)
{
    return (const char*) disc.fst + disc.entries * FST_ENTRY_SIZE +
           (be32(entry_at(i)) & 0xFFFFFF);
}

// A file's disc offset; a directory's parent.
static u32 entry_offset(u32 i)
{
    return be32(entry_at(i) + 4);
}

// A file's length; for a directory, the entry after its last child.
static u32 entry_size(u32 i)
{
    return be32(entry_at(i) + 8);
}

// The last small reads of the image, each made larger. The game opens a packed file twice: for its first 32 bytes, which say
// how much memory it needs, and then for all of it.
#define KEPT_SIZE 0x20000
#define KEPT_COUNT 8

static struct Kept {
    u64 at;
    u32 size; // 0: holds nothing
    u32 used; // the newest has the highest number
    u8 data[KEPT_SIZE] __attribute__((aligned(128)));
} kept[KEPT_COUNT];
static u32 kept_used;
volatile u32 ps3_dvd_reads, ps3_dvd_kb;

// Without a buffer, newlib's fread hands a read to the system as it is. With one, all of it goes through that buffer, block by
// block: a call to the system and a copy for each (docs/PSL1GHT-fixes.md, 25).
static FILE* open_direct(const char* path)
{
    FILE* f = fopen(path, "rb");
    struct stat st;

    if (f != NULL) {
        setvbuf(f, NULL, _IONBF, 0);
        if (fstat(fileno(f), &st) == 0) {
            OSReport("dvd: %s has blocks of %d bytes\n", path, (int) st.st_blksize);
        }
    }
    return f;
}

static bool disk_read(u64 at, u8* out, u32 n, size_t* got)
{
    if (fseek(disc.image, (long) at, SEEK_SET) != 0) {
        return false;
    }
    *got = fread(out, 1, n, disc.image);
    ps3_dvd_reads++;
    ps3_dvd_kb += (u32) (*got >> 10);
    return !ferror(disc.image);
}

// Bytes of the image's file.
static bool file_read(u64 at, u8* out, u32 n)
{
    struct Kept* k;
    size_t got;
    int i;

    while (n != 0) {
        struct Kept* oldest = &kept[0];

        for (i = 0, k = NULL; i < KEPT_COUNT; i++) {
            if (at - kept[i].at < kept[i].size) {
                k = &kept[i];
                break;
            }
            if (kept[i].used < oldest->used) {
                oldest = &kept[i];
            }
        }
        if (k == NULL) {
            if (n >= KEPT_SIZE / 2) {
                if (!disk_read(at, out, n, &got)) {
                    return false;
                }
                memset(out + got, 0, n - got);
                return true;
            }
            k = oldest;
            k->at = at & ~(u64) 0x7FF;
            k->size = 0;
            if (!disk_read(k->at, k->data, KEPT_SIZE, &got)) {
                return false;
            }
            if (got <= at - k->at) { // past the image's end
                memset(out, 0, n);
                return true;
            }
            k->size = (u32) got;
        }
        k->used = ++kept_used;
        got = k->size - (size_t) (at - k->at);
        got = got < n ? got : n;
        memcpy(out, k->data + (at - k->at), got);
        at += got;
        out += got;
        n -= (u32) got;
    }
    return true;
}

// Reads disc bytes from a plain or CISO image. Bytes past the image end read as 0.
static bool image_read(u64 offset, void* dst, u32 length)
{
    u8* out = dst;

    while (length != 0) {
        u64 at = offset;
        u32 n = length;
        bool stored = true;

        if (disc.source == SRC_CISO) {
            u64 block = offset / disc.ciso_block_size;
            u32 within = (u32) (offset % disc.ciso_block_size);
            if (n > disc.ciso_block_size - within) {
                n = disc.ciso_block_size - within;
            }
            stored = block < CISO_MAP_SIZE && disc.ciso_map[block] != CISO_UNUSED;
            if (stored) {
                at = CISO_HEADER_SIZE + (u64) disc.ciso_map[block] * disc.ciso_block_size +
                     within;
            }
        }
        if (stored) {
            if (!file_read(at, out, n)) {
                return false;
            }
        } else {
            memset(out, 0, n);
        }
        out += n;
        offset += n;
        length -= n;
    }
    return true;
}

// The file of an entry, under root/files, from its parent chain.
static bool entry_path(u32 entry, char* out, size_t size)
{
    u32 chain[MAX_FST_DEPTH];
    int count = 0;
    size_t len;

    for (; entry != 0; entry = disc.parent[entry]) {
        if (count == MAX_FST_DEPTH) {
            return false;
        }
        chain[count++] = entry;
    }
    len = (size_t) snprintf(out, size, "%s/files", disc.root);
    while (count > 0 && len < size) {
        len += (size_t) snprintf(out + len, size - len, "/%s", entry_name(chain[--count]));
    }
    return len < size;
}

// Bytes past the file end read as 0, as the GameCube reads 32-byte rounded sizes.
static bool folder_read(u32 entry, u32 offset, void* dst, u32 length)
{
    size_t got;

    if (disc.open_entry != entry) {
        char path[PATH_SIZE] = "";
        if (disc.open_file != NULL) {
            fclose(disc.open_file);
        }
        disc.open_entry = 0;
        disc.open_file = entry_path(entry, path, sizeof(path)) ? open_direct(path) : NULL;
        if (disc.open_file == NULL) {
            OSReport("dvd: cannot open %s\n", path);
            return false;
        }
        disc.open_entry = entry;
    }
    if (fseek(disc.open_file, (long) offset, SEEK_SET) != 0) {
        return false;
    }
    got = fread(dst, 1, length, disc.open_file);
    if (ferror(disc.open_file)) {
        return false;
    }
    memset((u8*) dst + got, 0, length - got);
    return true;
}

static u8* read_whole(const char* path, u32* size)
{
    FILE* f = fopen(path, "rb");
    long len;
    u8* data = NULL;

    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) == 0 && (len = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0) {
        // One more byte, so the last FST name always ends in a NUL.
        data = calloc(1, (size_t) len + 1);
        if (data != NULL && fread(data, 1, (size_t) len, f) != (size_t) len) {
            free(data);
            data = NULL;
        }
        *size = (u32) len;
    }
    fclose(f);
    return data;
}

static void unmount(void)
{
    int i;

    if (disc.open_file != NULL) {
        fclose(disc.open_file);
    }
    if (disc.image != NULL) {
        fclose(disc.image);
    }
    free(disc.ciso_map);
    free(disc.fst);
    free(disc.parent);
    memset(&disc, 0, sizeof(disc));
    for (i = 0; i < KEPT_COUNT; i++) {
        kept[i].size = 0;
    }
}

static bool open_image(const char* path, u8* header)
{
    u8 magic[8];
    u32 fst_offset;

    disc.image = open_direct(path);
    if (disc.image == NULL || fread(magic, 1, sizeof(magic), disc.image) != sizeof(magic)) {
        return false;
    }
    disc.source = SRC_IMAGE;
    if (memcmp(magic, "CISO", 4) == 0) {
        u8* map = malloc(CISO_MAP_SIZE);
        u32 stored = 0;
        u32 i;

        disc.ciso_block_size = le32(magic + 4);
        disc.ciso_map = malloc(CISO_MAP_SIZE * sizeof(u32));
        if (map == NULL || disc.ciso_map == NULL || disc.ciso_block_size == 0 ||
            fread(map, 1, CISO_MAP_SIZE, disc.image) != CISO_MAP_SIZE)
        {
            free(map);
            return false;
        }
        for (i = 0; i < CISO_MAP_SIZE; i++) {
            disc.ciso_map[i] = map[i] == 1 ? stored++ : CISO_UNUSED;
        }
        free(map);
        disc.source = SRC_CISO;
    }
    if (!image_read(0, header, HEADER_SIZE)) {
        return false;
    }
    fst_offset = be32(header + 0x424);
    disc.fst_size = be32(header + 0x428);
    if (disc.fst_size < FST_ENTRY_SIZE || disc.fst_size > 0x1000000) {
        return false;
    }
    disc.fst = calloc(1, disc.fst_size + 1);
    return disc.fst != NULL && image_read(fst_offset, disc.fst, disc.fst_size);
}

static bool open_folder(const char* path, u8* header)
{
    char file[PATH_SIZE];
    u32 size = 0;
    u8* boot;

    disc.source = SRC_FOLDER;
    snprintf(disc.root, sizeof(disc.root), "%s", path);
    snprintf(file, sizeof(file), "%s/sys/boot.bin", path);
    boot = read_whole(file, &size);
    if (boot == NULL || size < HEADER_SIZE) {
        free(boot);
        return false;
    }
    memcpy(header, boot, HEADER_SIZE);
    free(boot);
    snprintf(file, sizeof(file), "%s/sys/fst.bin", path);
    disc.fst = read_whole(file, &disc.fst_size);
    return disc.fst != NULL;
}

// Checks the FST and finds each entry's parent directory.
static bool load_fst(void)
{
    u32 stack[MAX_FST_DEPTH];
    u32 ends[MAX_FST_DEPTH];
    int depth = 0;
    u32 names_size;
    u32 i;

    disc.entries = be32(disc.fst + 8);
    if (disc.fst_size < FST_ENTRY_SIZE || disc.entries == 0 ||
        disc.entries > disc.fst_size / FST_ENTRY_SIZE)
    {
        return false;
    }
    names_size = disc.fst_size - disc.entries * FST_ENTRY_SIZE;
    disc.parent = calloc(disc.entries, sizeof(u32));
    if (disc.parent == NULL) {
        return false;
    }
    stack[0] = 0;
    ends[0] = disc.entries;
    for (i = 1; i < disc.entries; i++) {
        if ((be32(entry_at(i)) & 0xFFFFFF) >= names_size) {
            return false;
        }
        while (depth > 0 && i >= ends[depth]) {
            depth--;
        }
        disc.parent[i] = stack[depth];
        if (entry_is_dir(i)) {
            if (entry_size(i) <= i || entry_size(i) > ends[depth] || depth + 1 == MAX_FST_DEPTH) {
                return false;
            }
            depth++;
            stack[depth] = i;
            ends[depth] = entry_size(i);
        }
    }
    return true;
}

// What stays in memory (resident.h), by the start of its path. The sound packs first: the mode select waited 84 ms for one.
static const char* const resident_paths[] = { "snd/normal_se/", "init/", "vehicle/carcmntex.tpl", "cam/", "stage/COLI", "enemy_line/",
    "motion/BIGFISH", "jpeg/compo.arc", "bmp_e/bmp_rac.tpl.lz", "bmp_e/bmp_view.tpl.lz", "bmp_e/bmp_adv", "bmp_e/bmp_sel", "bmp_e/bmp_sto",
    "bmp_e/bmp_gra.tpl.lz", "bmp_e/bmp_res", "bmp_e/carname/", "bmp_e/stg/", "stage/selst", "fze.sel.rel", "bmp_e/bmp_cha" };
// Those that a scene unpacks as it opens are unpacked here too.
static const char* const unpacked_paths[] = { "bmp_e/bmp_rac.tpl.lz", "bmp_e/bmp_view.tpl.lz", "bmp_e/bmp_advgc.tpl.lz",
    "bmp_e/bmp_sel.tpl.lz", "bmp_e/bmp_selgf.tpl.lz", "bmp_e/bmp_sel1", "bmp_e/bmp_sel4p.tpl.lz", "bmp_e/bmp_selfa.tpl.lz", "bmp_e/bmp_selta.tpl.lz", "bmp_e/bmp_res.tpl.lz", "bmp_e/bmp_resgc.tpl.lz" };

// Not in the tests without early.c.
void ps3_early_keep(uint32_t disc, const uint8_t* file, uint32_t size) __attribute__((weak));

static bool starts_with(u32 entry, const char* start)
{
    char path[PATH_SIZE];

    return !entry_is_dir(entry) && entry_path(entry, path, sizeof(path)) &&
           strncmp(path + strlen(disc.root) + 7, start, strlen(start)) == 0; // after "/files/"
}

static void keep_unpacked(void)
{
    u32 k, i;

    for (k = 0; ps3_early_keep != NULL && k < sizeof(unpacked_paths) / sizeof(unpacked_paths[0]); k++) {
        for (i = 1; i < disc.entries; i++) {
            const u8* p = starts_with(i, unpacked_paths[k]) ? ps3_resident_at(entry_offset(i), entry_size(i)) : NULL;

            if (p != NULL) {
                ps3_early_keep(entry_offset(i), p, entry_size(i));
            }
        }
    }
}

static void want_residents(void)
{
    u32 k, i;

    ps3_resident_reset();
    // Files of a folder are not in one piece; they are read as before.
    if (disc.source == SRC_FOLDER) {
        return;
    }
    for (k = 0; k < sizeof(resident_paths) / sizeof(resident_paths[0]); k++) {
        for (i = 1; i < disc.entries; i++) {
            if (starts_with(i, resident_paths[k])) {
                ps3_resident_want(entry_offset(i), entry_size(i));
            }
        }
    }
}

static volatile bool ahead_asked;

// The game opens vehicle/<name>_p.arc.lz when a player has chosen that machine. Seconds later the machine settings, and then the
// race, want the pictures in vehicle/<name>/, one after another while the picture stands still.
static void read_ahead(u32 entry)
{
    static const char tail[] = "_p.arc.lz";
    const char* const name = entry_name(entry);
    const size_t length = strlen(name);
    const u32 dir = disc.parent[entry];
    u32 i, k, from = 0xFFFFFFFF, to = 0;

    if (disc.source == SRC_FOLDER || length < sizeof(tail) || strcmp(name + length - (sizeof(tail) - 1), tail) != 0) {
        return;
    }
    for (i = dir + 1; i < entry_size(dir); i = entry_is_dir(i) ? entry_size(i) : i + 1) {
        if (!entry_is_dir(i) || strncmp(entry_name(i), name, length - (sizeof(tail) - 1)) != 0 ||
            entry_name(i)[length - (sizeof(tail) - 1)] != '\0') {
            continue;
        }
        for (k = i + 1; k < entry_size(i); k++) {
            if (!entry_is_dir(k)) {
                from = entry_offset(k) < from ? entry_offset(k) : from;
                to = entry_offset(k) + entry_size(k) > to ? entry_offset(k) + entry_size(k) : to;
            }
        }
        if (from < to) {
            ps3_resident_ahead(from, to - from);
            ps_mutex_lock(&req_lock);
            ahead_asked = true;
            ps_cond_broadcast(&req_cond);
            ps_mutex_unlock(&req_lock);
        }
        return;
    }
}

// Reads one more piece. False when there is nothing left to do.
static bool read_resident(void)
{
    const u32 reads = ps3_dvd_reads, kb = ps3_dvd_kb;
    u32 at, size;
    void* dst;
    bool ok;

    if (!ps3_resident_next(&at, &dst, &size)) {
        static u32 told;

        if (told != ps3_resident_held()) {
            told = ps3_resident_held();
            ps3_log("dvd: %u KB of the disc's files stay in memory\n", told >> 10);
            keep_unpacked();
        }
        return false;
    }
    ps_mutex_lock(&io_lock);
    ok = image_read(at, dst, size);
    // Not reads that anything waited for.
    ps3_dvd_reads = reads;
    ps3_dvd_kb = kb;
    ps_mutex_unlock(&io_lock);
    ps3_resident_got(ok);
    return true;
}

bool ps3_dvd_mount(const char* path)
{
    u8 header[HEADER_SIZE];
    struct stat st;
    bool ok;

    ps_mutex_lock(&io_lock);
    unmount();
    if (stat(path, &st) != 0) {
        ps_mutex_unlock(&io_lock);
        OSReport("dvd: %s not found\n", path);
        return false;
    }
    ok = S_ISDIR(st.st_mode) ? open_folder(path, header) : open_image(path, header);
    ok = ok && be32(header + 0x1C) == DISC_MAGIC && load_fst();
    if (!ok) {
        unmount();
        ps_mutex_unlock(&io_lock);
        OSReport("dvd: %s is not a GameCube disc\n", path);
        return false;
    }
    memcpy(&disc.id, header, sizeof(disc.id));
    want_residents();
    ps_mutex_unlock(&io_lock);

    OSReport("dvd: %s: %.4s%.2s revision %d, %u entries\n", path, disc.id.gameName,
             disc.id.company, disc.id.gameVersion, disc.entries);
    current_dir = 0;
    if (!is_wanted(&disc.id, "")) {
        OSReport("dvd: the game is built from " GAME_ID GAME_COMPANY " revision %d\n", GAME_VERSION);
    }
    return true;
}

// The disc ID of an image or extracted folder, without mounting it.
static bool dol_read(u32 offset, void* dst, u32 length)
{
    char path[PATH_SIZE];
    FILE* f;
    bool ok;

    if (disc.source != SRC_FOLDER) {
        u8 at[4];

        return disc.source != SRC_NONE && image_read(0x420, at, 4) && image_read((u64) be32(at) + offset, dst, length);
    }
    ok = snprintf(path, sizeof(path), "%s/sys/main.dol", disc.root) < (int) sizeof(path);
    f = ok ? fopen(path, "rb") : NULL;
    if (f == NULL) {
        return false;
    }
    ok = fseek(f, (long) offset, SEEK_SET) == 0 && fread(dst, 1, length, f) == length;
    fclose(f);
    return ok;
}

bool ps3_dvd_read_dol(u32 address, void* dst, u32 size)
{
    // 18 sections: file offsets, then addresses, then sizes.
    u8 header[18 * 12];
    bool ok;
    int i;

    ps_mutex_lock(&io_lock);
    ok = dol_read(0, header, sizeof(header));
    for (i = 0; ok && i < 18; i++) {
        u32 start = be32(header + 72 + i * 4), length = be32(header + 144 + i * 4);

        if (length >= size && address >= start && address - start <= length - size) {
            ok = dol_read(be32(header + i * 4) + (address - start), dst, size);
            break;
        }
    }
    ps_mutex_unlock(&io_lock);
    if (!ok || i == 18) {
        OSReport("dvd: main.dol has no %u bytes at %08X\n", size, address);
        memset(dst, 0, size);
        return false;
    }
    return true;
}

static bool probe(const char* path, bool folder, DVDDiskID* id)
{
    char file[PATH_SIZE];
    u8 header[CISO_HEADER_SIZE];
    long at = 0;
    FILE* f;
    bool ok;

    if (folder) {
        snprintf(file, sizeof(file), "%s/sys/boot.bin", path);
        path = file;
    }
    f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    ok = fread(header, 1, 0x20, f) == 0x20;
    // A CISO stores the disc from 0x8000 on, if its first block is present.
    if (ok && !folder && memcmp(header, "CISO", 4) == 0) {
        ok = fread(header + 0x20, 1, CISO_HEADER_SIZE - 0x20, f) == CISO_HEADER_SIZE - 0x20 &&
             header[8] == 1;
        at = CISO_HEADER_SIZE;
        ok = ok && fseek(f, at, SEEK_SET) == 0 && fread(header, 1, 0x20, f) == 0x20;
    }
    fclose(f);
    if (!ok || be32(header + 0x1C) != DISC_MAGIC) {
        return false;
    }
    memcpy(id, header, sizeof(*id));
    return true;
}

static bool has_disc_extension(const char* name)
{
    static const char* const exts[] = { ".iso", ".gcm", ".ciso" };
    size_t len = strlen(name);
    size_t i;

    for (i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        size_t n = strlen(exts[i]);
        if (len > n && strcasecmp(name + len - n, exts[i]) == 0) {
            return true;
        }
    }
    return false;
}

// want: a game ID from disc.txt, or empty for the disc the game is built from.
static bool is_wanted(const DVDDiskID* id, const char* want)
{
    if (want[0] != '\0') {
        return strncasecmp(id->gameName, want, 4) == 0 &&
               strncasecmp(id->company, want + 4, 2) == 0;
    }
    return memcmp(id->gameName, GAME_ID, 4) == 0 && memcmp(id->company, GAME_COMPANY, 2) == 0 &&
           id->gameVersion == GAME_VERSION;
}

static bool scan(const char* dir, int depth, const char* want, char* out)
{
    DIR* d = opendir(dir);
    struct dirent* e;
    bool found = false;

    if (d == NULL) {
        return false;
    }
    while (!found && (e = readdir(d)) != NULL) {
        char path[PATH_SIZE];
        struct stat st;
        DVDDiskID id;
        bool folder;

        if (e->d_name[0] == '.' ||
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= (int) sizeof(path) ||
            stat(path, &st) != 0)
        {
            continue;
        }
        folder = S_ISDIR(st.st_mode);
        if ((folder || has_disc_extension(e->d_name)) && probe(path, folder, &id)) {
            OSReport("dvd: found %.4s%.2s revision %d at %s\n", id.gameName, id.company,
                     id.gameVersion, path);
            if (is_wanted(&id, want)) {
                snprintf(out, PATH_SIZE, "%s", path);
                found = true;
            }
        } else if (folder && depth < MAX_SCAN_DEPTH) {
            found = scan(path, depth + 1, want, out);
        }
    }
    closedir(d);
    return found;
}

bool ps3_dvd_mount_default(void)
{
    char want[PATH_SIZE] = "";
    char path[PATH_SIZE];
    FILE* f = fopen(PS3_APP_DIR "/disc.txt", "r");
    int i;

    if (f != NULL) {
        if (fgets(want, sizeof(want), f) != NULL) {
            want[strcspn(want, "\r\n")] = '\0';
        }
        fclose(f);
    }
    if (strchr(want, '/') != NULL) {
        return ps3_dvd_mount(want);
    }
    if (want[0] != '\0' && strlen(want) != 6) {
        OSReport("dvd: disc.txt holds \"%s\", which is neither a game ID nor a path\n", want);
        return false;
    }
    if (scan(PS3_APP_DIR "/games", 0, want, path)) {
        return ps3_dvd_mount(path);
    }
    for (i = 0; i < 8; i++) {
        char root[32];
        snprintf(root, sizeof(root), "/dev_usb%03d/games", i);
        if (scan(root, 0, want, path)) {
            return ps3_dvd_mount(path);
        }
    }
    OSReport("dvd: no %s disc in %s/games or /dev_usbNNN/games\n",
             want[0] != '\0' ? want : GAME_ID GAME_COMPANY, PS3_APP_DIR);
    return false;
}

void ps3_dvd_set_notify(void (*fn)(void))
{
    notify = fn;
}

void ps3_dvd_dispatch(void)
{
    for (;;) {
        BOOL enabled = OSDisableInterrupts();
        DVDFileInfo* file;
        Request r;
        s32 result;

        if (pending_head == pending_tail) {
            OSRestoreInterrupts(enabled);
            return;
        }
        r = pending[pending_head % MAX_PENDING].request;
        result = pending[pending_head % MAX_PENDING].result;
        pending_head++;
        file = r.file;
        file->cb.state = result == DVD_RESULT_CANCELED ? DVD_STATE_CANCELED
                         : result < 0                  ? DVD_STATE_FATAL_ERROR
                                                       : DVD_STATE_END;
        OSRestoreInterrupts(enabled);
        ps3_diag.dvd_callbacks++;
        ps3_diag_at.intr_site = "DVD callback";
        if (r.callback != NULL) {
            r.callback(result, file);
        }
        if (r.cancel_callback != NULL) {
            r.cancel_callback(0, &file->cb);
        }
    }
}

// The read thread: hands over its request, the first one. Copied with interrupts disabled, so that a cancel finds it
// either here or in pending. False while no callback can be taken.
static bool post(s32 result)
{
    BOOL enabled = OSDisableInterrupts();
    Request* r = &requests[req_head % MAX_PENDING];

    if (pending_tail - pending_head == MAX_PENDING) {
        OSRestoreInterrupts(enabled);
        return false;
    }
    pending[pending_tail % MAX_PENDING].request = *r;
    pending[pending_tail % MAX_PENDING].result = result;
    pending_tail++;
    ps_mutex_lock(&req_lock);
    req_head++;
    ps_cond_broadcast(&req_cond);
    ps_mutex_unlock(&req_lock);
    OSRestoreInterrupts(enabled);
    if (notify != NULL) {
        notify();
    }
    return true;
}

static void raise_dvd(void)
{
    ps3_intr_raise(PS3_INTR_DVD);
}

// Reads the parts of a request. Returns the bytes read, or a DVD_RESULT_* error.
static s32 read_file(DVDFileInfo* file, void* addr, s32 length, s32 offset, const volatile bool* cancelled)
{
    bool ok = disc.source != SRC_NONE && length >= 0 && offset >= 0 && (u32) offset <= file->length;
    s32 done = 0;

    file->cb.transferredSize = 0;
    while (ok && done < length) {
        u32 n = (u32) (length - done) < READ_PART ? (u32) (length - done) : READ_PART;
        u8* dst = (u8*) addr + done;

        if (cancelled != NULL && *cancelled) {
            return DVD_RESULT_CANCELED;
        }
        if (disc.source == SRC_FOLDER || !ps3_resident_read(file->startAddr + (u32) (offset + done), dst, n)) {
            ps_mutex_lock(&io_lock);
            ok = disc.source == SRC_FOLDER ? folder_read(file->startAddr, (u32) (offset + done), dst, n)
                                           : image_read((u64) file->startAddr + (u32) (offset + done), dst, n);
            ps_mutex_unlock(&io_lock);
        }
        if (ok) {
            ps3_mem_written(dst, n);
            done += (s32) n;
            file->cb.transferredSize = (u32) done;
        }
    }
    if (!ok) {
        OSReport("dvd: reading %d bytes at %d failed\n", length, offset);
        return DVD_RESULT_FATAL_ERROR;
    }
    return length;
}

// Reads in request order, so the callbacks keep that order too.
static void reader_main(void* arg)
{
    u32 quiet = 0; // waits of 10 ms without a request
    bool more = true;

    // Not before the game: what it reads in a race or a menu would cost pictures.
    ps_thread_set_priority(PS_PRIORITY_GAME);
    for (;;) {
        Request* r;
        s32 result;

        ps_mutex_lock(&req_lock);
        while (req_head == req_tail) {
            if (ahead_asked) {
                ahead_asked = false;
                more = true;
                quiet = 5;
            }
            if (!more) {
                ps_cond_wait(&req_cond, &req_lock);
                continue;
            }
            // Between two pieces too: music and movies are read in small parts all the time.
            ps_cond_timedwait(&req_cond, &req_lock, 10000);
            if (req_head == req_tail && ++quiet > 5) {
                ps_mutex_unlock(&req_lock);
                more = read_resident();
                ps_mutex_lock(&req_lock);
            }
        }
        quiet = 0;
        // Its place in the ring is free only after post.
        r = &requests[req_head % MAX_PENDING];
        ps_mutex_unlock(&req_lock);
        if (!r->cancelled) {
            r->file->cb.state = DVD_STATE_BUSY;
        }
        result = read_file(r->file, r->addr, r->length, r->offset, &r->cancelled);
        // Full only while interrupts stay off: wait for the dispatch to make room.
        while (!post(result)) {
            ps_mutex_lock(&req_lock);
            ps_cond_timedwait(&req_cond, &req_lock, 1000);
            ps_mutex_unlock(&req_lock);
        }
    }
}

void DVDInit(void)
{
    static bool started;

    ps3_intr_set_handler(PS3_INTR_DVD, ps3_dvd_dispatch);
    ps3_dvd_set_notify(raise_dvd);
    if (disc.source == SRC_NONE) {
        ps3_dvd_mount_default();
    }
    if (!started) {
        started = true;
        ps_thread_start(reader_main, NULL, "DVD");
    }
}

static s32 path_to_entry(const char* path)
{
    u32 cur = *path == '/' ? 0 : current_dir;

    if (disc.source == SRC_NONE) {
        return -1;
    }
    while (*path != '\0') {
        const char* end;
        size_t len;
        u32 i;

        while (*path == '/') {
            path++;
        }
        if (*path == '\0') {
            break;
        }
        end = strchr(path, '/');
        len = end != NULL ? (size_t) (end - path) : strlen(path);
        if (len == 2 && path[0] == '.' && path[1] == '.') {
            cur = disc.parent[cur];
        } else if (len != 1 || path[0] != '.') {
            if (!entry_is_dir(cur)) {
                return -1;
            }
            // The SDK compares names without case.
            for (i = cur + 1; i < entry_size(cur); i = entry_is_dir(i) ? entry_size(i) : i + 1) {
                const char* name = entry_name(i);
                // Most differ in the first letter.
                if (((name[0] ^ path[0]) & 0x5F) == 0 && strncasecmp(name, path, len) == 0 && name[len] == '\0') {
                    break;
                }
            }
            if (i >= entry_size(cur)) {
                return -1;
            }
            cur = i;
        }
        path += len;
    }
    return (s32) cur;
}

u8* ps3_dvd_read_file(const char* path, u32* size)
{
    s32 entry;
    u8* data;
    bool ok;

    // The pad may start before the game starts the disc.
    if (disc.source == SRC_NONE) {
        ps3_dvd_mount_default();
    }
    entry = path_to_entry(path);
    if (entry < 0 || entry_is_dir((u32) entry)) {
        return NULL;
    }
    *size = entry_size((u32) entry);
    data = malloc(*size);
    if (data == NULL) {
        return NULL;
    }
    ps_mutex_lock(&io_lock);
    ok = disc.source == SRC_FOLDER ? folder_read((u32) entry, 0, data, *size)
                                   : image_read(entry_offset((u32) entry), data, *size);
    ps_mutex_unlock(&io_lock);
    if (!ok) {
        free(data);
        return NULL;
    }
    return data;
}

// Not in the tests without the backend. Files are opened when another scene comes.
void gx_rsx_scene(void) __attribute__((weak));

// Each path in the log, as a trail of what the game loads (step 3 diagnostics).
s32 DVDConvertPathToEntrynum(const char* path)
{
    s32 entry = path_to_entry(path);

    OSReport("dvd: %s -> %d\n", path, entry);
    if (gx_rsx_scene != NULL) {
        gx_rsx_scene();
    }
    if (entry > 0) {
        read_ahead((u32) entry);
    }
    return entry;
}

BOOL DVDFastOpen(s32 entrynum, DVDFileInfo* fileInfo)
{
    if (disc.source == SRC_NONE || entrynum <= 0 || (u32) entrynum >= disc.entries ||
        entry_is_dir((u32) entrynum))
    {
        return FALSE;
    }
    // A folder has no disc offsets, so startAddr holds the entry there.
    fileInfo->startAddr =
        disc.source == SRC_FOLDER ? (u32) entrynum : entry_offset((u32) entrynum);
    fileInfo->length = entry_size((u32) entrynum);
    fileInfo->callback = NULL;
    fileInfo->cb.state = DVD_STATE_END;
    return TRUE;
}

BOOL DVDOpen(const char* fileName, DVDFileInfo* fileInfo)
{
    s32 entry = DVDConvertPathToEntrynum(fileName);

    if (entry < 0) {
        OSReport("Warning: DVDOpen(): file '%s' was not found\n", fileName);
        return FALSE;
    }
    return DVDFastOpen(entry, fileInfo);
}

BOOL DVDClose(DVDFileInfo* fileInfo)
{
    DVDCancel(&fileInfo->cb);
    return TRUE;
}

BOOL DVDChangeDir(const char* dirName)
{
    s32 entry = path_to_entry(dirName);

    if (entry < 0 || !entry_is_dir((u32) entry)) {
        return FALSE;
    }
    current_dir = (u32) entry;
    return TRUE;
}

// All reads have the same priority: the game gives each of them 2.
BOOL DVDReadAsyncPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset,
                      DVDCallback callback, s32 prio)
{
    Request* r;

    ps3_diag.dvd_reads++;
    fileInfo->callback = callback;
    ps_mutex_lock(&req_lock);
    while (req_tail - req_head == MAX_PENDING) {
        ps_cond_wait(&req_cond, &req_lock);
    }
    r = &requests[req_tail % MAX_PENDING];
    r->file = fileInfo;
    r->addr = addr;
    r->length = length;
    r->offset = offset;
    r->callback = callback;
    r->cancelled = false;
    r->cancel_callback = NULL;
    fileInfo->cb.length = (u32) length;
    fileInfo->cb.addr = addr;
    fileInfo->cb.transferredSize = 0;
    fileInfo->cb.state = DVD_STATE_WAITING;
    req_tail++;
    ps_cond_broadcast(&req_cond);
    ps_mutex_unlock(&req_lock);
    return TRUE;
}

static bool finished(const DVDCommandBlock* block)
{
    s32 state = *(const volatile s32*) &block->state;

    return state == DVD_STATE_END || state == DVD_STATE_FATAL_ERROR || state == DVD_STATE_CANCELED;
}

static void wake_waiters(s32 result, DVDFileInfo* fileInfo)
{
    OSWakeupThread(&wait_queue);
}

// The caller sleeps, as on the GameCube, so the other game threads run during a load.
s32 DVDReadPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset, s32 prio)
{
    BOOL enabled;
    s32 result;

    if (!ps3_thread_can_sleep()) {
        ps3_diag.dvd_reads++;
        result = read_file(fileInfo, addr, length, offset, NULL);
        fileInfo->cb.state = result < 0 ? DVD_STATE_FATAL_ERROR : DVD_STATE_END;
        return result;
    }
    DVDReadAsyncPrio(fileInfo, addr, length, offset, wake_waiters, prio);
    enabled = OSDisableInterrupts();
    while (!finished(&fileInfo->cb)) {
        OSSleepThread(&wait_queue);
    }
    result = fileInfo->cb.state == DVD_STATE_END        ? (s32) fileInfo->cb.transferredSize
             : fileInfo->cb.state == DVD_STATE_CANCELED ? DVD_RESULT_CANCELED
                                                        : DVD_RESULT_FATAL_ERROR;
    OSRestoreInterrupts(enabled);
    return result;
}

u32 DVDGetTransferredSize(DVDFileInfo* fileInfo)
{
    return fileInfo->cb.transferredSize;
}

s32 DVDGetCommandBlockStatus(const DVDCommandBlock* block)
{
    // An OS call, so a thread that polls it lets the others run.
    BOOL enabled = OSDisableInterrupts();
    s32 state = block->state;

    OSRestoreInterrupts(enabled);
    return state;
}

// The read's own callback gets DVD_RESULT_CANCELED, then callback gets 0; a read that is over keeps its result.
BOOL DVDCancelAsync(DVDCommandBlock* block, DVDCBCallback callback)
{
    BOOL enabled = OSDisableInterrupts();
    Request* found = NULL;
    u32 i;

    for (i = pending_head; i != pending_tail; i++) {
        if (&pending[i % MAX_PENDING].request.file->cb == block) {
            found = &pending[i % MAX_PENDING].request;
        }
    }
    if (found == NULL) {
        ps_mutex_lock(&req_lock);
        for (i = req_head; i != req_tail; i++) {
            if (&requests[i % MAX_PENDING].file->cb == block) {
                found = &requests[i % MAX_PENDING];
                found->cancelled = true;
            }
        }
        ps_mutex_unlock(&req_lock);
    }
    if (found != NULL) {
        found->cancel_callback = callback;
    } else if (callback != NULL) {
        callback(0, block);
    }
    OSRestoreInterrupts(enabled);
    return TRUE;
}

static void wake_cancelled(s32 result, DVDCommandBlock* block)
{
    OSWakeupThread(&wait_queue);
}

s32 DVDCancel(DVDCommandBlock* block)
{
    BOOL enabled = OSDisableInterrupts();

    DVDCancelAsync(block, wake_cancelled);
    while (!finished(block)) {
        OSSleepThread(&wait_queue);
    }
    OSRestoreInterrupts(enabled);
    return 0;
}

DVDDiskID* DVDGetCurrentDiskID(void)
{
    return &disc.id;
}

// Reads never wait for a drive, and no cover opens.
s32 DVDGetDriveStatus(void)
{
    return DVD_STATE_END;
}

BOOL DVDCheckDisk(void)
{
    return disc.source != SRC_NONE;
}
