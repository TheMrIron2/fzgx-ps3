// Host test of sdk/card.c on a folder of its own: what the calls return, the result that they leave for
// CARDGetResultCode, and that a file is the same after the card is mounted again.
#define PS3_CARD_DIR "/tmp/fzgx-card-test"
#include "../sdk/card.c"

#define finish finish_test // card.c has another
#include "test_host.h"

Ps3Diag ps3_diag;
Ps3DiagAt ps3_diag_at;

static DVDDiskID disk = { "GFZE", "8P" };
static Ps3IntrHandler handler;
static int called;
static s32 call_result;

DVDDiskID* DVDGetCurrentDiskID(void) { return &disk; }
void ps3_intr_set_handler(int source, Ps3IntrHandler h) { handler = h; }
void ps3_intr_raise(int source) { handler(); }
BOOL OSDisableInterrupts(void) { return TRUE; }
BOOL OSRestoreInterrupts(BOOL level) { return TRUE; }
OSTime OSGetTime(void) { return 0; }
void DCStoreRange(void* addr, u32 size) {}

static void on_done(s32 chan, s32 result)
{
    called++;
    call_result = result;
}

static u8 work[5 * SECTOR], out[2 * SECTOR], in[2 * SECTOR];

// The game's own way: the callback is none, and it polls the result.
static void test_results(void)
{
    CARDFileInfo info;
    CARDStat stat;
    s32 bytes, count;

    CHECK(CARDMountAsync(0, work, NULL, NULL) == CARD_RESULT_READY && CARDGetResultCode(0) == CARD_RESULT_READY);
    CHECK(CARDGetResultCode(1) == CARD_RESULT_NOCARD);
    // Each error replaces a success, and each success an error.
    CHECK(CARDOpen(0, "none.dat", &info) == CARD_RESULT_NOFILE && CARDGetResultCode(0) == CARD_RESULT_NOFILE);
    CHECK(CARDFreeBlocks(0, &bytes, &count) == CARD_RESULT_READY && CARDGetResultCode(0) == CARD_RESULT_READY);
    CHECK(bytes == USER_BLOCKS * SECTOR && count == CARD_MAX_FILE);
    // A machine's garage that was never saved: the game asks for this rename and then polls.
    CHECK(CARDRenameAsync(0, "none.000", "none.dat", NULL) == CARD_RESULT_NOFILE);
    CHECK(CARDGetResultCode(0) == CARD_RESULT_NOFILE);
    CHECK(CARDCreateAsync(0, "a.dat", 2 * SECTOR, &info, on_done) == CARD_RESULT_READY);
    CHECK(called == 1 && call_result == CARD_RESULT_READY && CARDGetResultCode(0) == CARD_RESULT_READY);
    CHECK(CARDCreateAsync(0, "a.dat", SECTOR, &info, on_done) == CARD_RESULT_EXIST);
    CHECK(called == 1 && CARDGetResultCode(0) == CARD_RESULT_EXIST);
    CHECK(CARDCreateAsync(0, "big.dat", USER_BLOCKS * SECTOR, &info, NULL) == CARD_RESULT_INSSPACE);
    CHECK(CARDGetResultCode(0) == CARD_RESULT_INSSPACE);
    CHECK(CARDOpen(0, "a.dat", &info) == CARD_RESULT_READY && CARDGetResultCode(0) == CARD_RESULT_READY);
    CHECK(CARDReadAsync(&info, in, 2 * SECTOR, SECTOR, NULL) == CARD_RESULT_LIMIT);
    CHECK(CARDGetResultCode(0) == CARD_RESULT_LIMIT);
    CHECK(CARDGetStatus(0, info.fileNo, &stat) == CARD_RESULT_READY && stat.length == 2 * SECTOR);
    CHECK(CARDGetStatus(0, info.fileNo + 1, &stat) == CARD_RESULT_NOFILE && CARDGetResultCode(0) == CARD_RESULT_NOFILE);
    CHECK(CARDDeleteAsync(0, "none.dat", NULL) == CARD_RESULT_NOFILE && CARDDelete(0, "a.dat") == CARD_RESULT_READY);
}

static void test_files(void)
{
    CARDFileInfo info;
    int i;

    for (i = 0; i < (int) sizeof(out); i++) {
        out[i] = (u8) (i * 7 + i / 251);
    }
    CHECK(CARDCreateAsync(0, "save.000", sizeof(out), &info, NULL) == CARD_RESULT_READY);
    CHECK(CARDWriteAsync(&info, out, SECTOR, 0, NULL) == CARD_RESULT_READY);
    CHECK(CARDWriteAsync(&info, out + SECTOR, SECTOR, SECTOR, on_done) == CARD_RESULT_READY && call_result == 0);
    CHECK(CARDClose(&info) == CARD_RESULT_READY);
    CHECK(CARDRename(0, "save.000", "save.dat") == CARD_RESULT_READY);
    CHECK(CARDUnmount(0) == CARD_RESULT_READY && CARDOpen(0, "save.dat", &info) == CARD_RESULT_NOCARD);
    CHECK(CARDMount(0, work, NULL) == CARD_RESULT_READY);
    CHECK(CARDOpen(0, "save.000", &info) == CARD_RESULT_NOFILE && CARDOpen(0, "save.dat", &info) == CARD_RESULT_READY);
    CHECK(CARDReadAsync(&info, in, sizeof(in), 0, NULL) == CARD_RESULT_READY && memcmp(in, out, sizeof(in)) == 0);
    // Another game's file stays out of reach.
    disk.gameName[3] = 'P';
    CHECK(CARDOpen(0, "save.dat", &info) == CARD_RESULT_NOFILE);
    disk.gameName[3] = 'E';
    CHECK(CARDDelete(0, "save.dat") == CARD_RESULT_READY);
    CARDUnmount(0);
}

int main(void)
{
    CARDInit();
    CHECK(CARDMount(0, work, NULL) == CARD_RESULT_READY);
    CARDFormatAsync(0, NULL);
    test_results();
    test_files();
    puts(failures == 0 ? "PASS" : "FAIL");
    return failures != 0;
}
