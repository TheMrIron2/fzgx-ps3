// The program of the SPUs that nothing else needs: it converts textures, block by block and together with the PPU, and decodes
// the start line's video. It ends when antialiasing on the SPUs begins (vxjob_cell.c).
#include "tex_shared.h"
#include "vxspu_io.h"

// The host tests run it on threads.
#ifdef __SPU__
#define LOCAL static
#else
#define LOCAL static __thread
#endif

LOCAL uint32_t line[32] __attribute__((aligned(128)));
LOCAL struct {
    TexJob job __attribute__((aligned(128)));
    uint32_t pal[256] __attribute__((aligned(128)));
} have;
LOCAL __typeof__(((TexShared*) 0)->worker[0]) mine;
LOCAL uint32_t have_number;

_Static_assert(sizeof(mine) == 128 && __builtin_offsetof(TexShared, job) == 128 &&
               __builtin_offsetof(TexShared, pal) - 128 == __builtin_offsetof(__typeof__(have), pal), "layout");

// The number of a block nobody has, or -1; line gets the job's number.
static int take(uint32_t shared_ea)
{
#ifdef __SPU__
    do {
        mfc_getllar(line, shared_ea, 0, 0);
        mfc_read_atomic_status();
        spu_dsync();
        if (((volatile uint32_t*) line)[0] == 0) {
            return -1;
        }
        line[0]--;
        spu_dsync();
        mfc_putllc(line, shared_ea, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
    return (int) line[0];
#else
    TexShared* s = (TexShared*) (uintptr_t) shared_ea;
    uint32_t left = __atomic_load_n(&s->left, __ATOMIC_ACQUIRE);

    do {
        if (left == 0) {
            return -1;
        }
    } while (!__atomic_compare_exchange_n(&s->left, &left, left - 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    // It stays until this block is done.
    line[1] = s->number;
    return (int) left - 1;
#endif
}

// Works while blocks are left. memory: TEX_BLOCK_BYTES * 2, 128-byte aligned.
int tex_spu_step(uint32_t shared_ea, uint32_t worker, uint8_t* memory)
{
    uint8_t *in = memory, *out = memory + TEX_BLOCK_BYTES;
    VxGather list[TEX_BLOCK] __attribute__((aligned(16)));
    TexPlace p;
    uint32_t i;
    int n, blocks = 0;

    vxio_get(line, shared_ea, 128);
    if (line[0] == 0) {
        return 0;
    }
    load_begin();
    while ((n = take(shared_ea)) >= 0) {
        if (mine.number != line[1]) {
            vxio_get(&have, shared_ea + 128, sizeof(have));
            mine.number = line[1];
            mine.done = 0;
            mine.sum = (TexSum) { 0 };
        }
        tex_block_place(&have.job, (uint32_t) n, &p);
        for (i = 0; i < p.src_rows; i++) {
            list[i] = (VxGather) { p.src_row, p.src + i * p.src_step };
        }
        vxio_gather(in, list, p.src_rows);
        tex_block(&have.job, &p, in, 0, out, have.pal, &mine.sum);
        for (i = 0; i < p.dst_rows; i++) {
            list[i] = (VxGather) { p.dst_row, p.dst + i * p.dst_step };
        }
        vxio_spread(out, list, p.dst_rows);
        mine.done++;
        blocks++;
        // The texels are there before the count.
        vxio_put(&mine, shared_ea + __builtin_offsetof(TexShared, worker) + worker * sizeof(mine), sizeof(mine));
    }
    load_end(&mine.load);
    return blocks;
}

#ifdef __SPU__
#include <sys/spu_thread.h>

#include "jpeg_shared.h"
#include "list_shared.h"

int jpeg_spu_step(uint32_t shared_ea, uint8_t* memory);
int list_spu_step(uint32_t shared_ea, uint8_t* memory);

// arg: the TexShared; the worker's number in the upper half.
int main(uint64_t arg)
{
    static uint8_t memory[JPEG_MEMORY > LIST_MEMORY ? JPEG_MEMORY : LIST_MEMORY] __attribute__((aligned(128)));
    const uint32_t shared_ea = (uint32_t) arg, worker = (uint32_t) (arg >> 32);

    _Static_assert(LIST_MEMORY >= 2 * TEX_BLOCK_BYTES, "the blocks do not fit");
    spu_write_decrementer(0xFFFFFFFF);
    // The numbers go on where the programs before these ended.
    vxio_get(&mine, shared_ea + __builtin_offsetof(TexShared, worker) + worker * sizeof(mine), sizeof(mine));
    mine.number = 0;
    for (;;) {
        if (tex_spu_step(shared_ea, worker, memory)) {
            continue;
        }
        // One at a time: the PPU waits for a texture.
        if (line[4] != 0) {
            load_begin();
            if (list_spu_step(line[4], memory)) {
                load_end(&mine.load);
                vxio_put(&mine, shared_ea + __builtin_offsetof(TexShared, worker) + worker * sizeof(mine), sizeof(mine));
                continue;
            }
            load_clock.on = 0;
        }
        // Not before the lists that were asked for until then are done.
        if (line[2]) {
            break;
        }
        if (line[3] != 0 && worker == 0) {
            jpeg_spu_step(line[3], memory);
        }
        vxio_wait_us(20);
    }
    spu_thread_exit(0);
    return 0;
}
#endif
