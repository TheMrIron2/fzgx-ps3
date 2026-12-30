// The program of the SPUs that nothing else needs: it converts display lists and textures from one queue (listspu.c), and decodes the
// start line's video. It ends when antialiasing on the SPUs begins (vxjob_cell.c).
#include "list_shared.h"
#include "tex_shared.h"
#include "vxspu_io.h"

// memory: LIST_MEMORY, 128-byte aligned.
void tex_spu_part(const TexPart* part, TexSum* sum, uint8_t* memory)
{
    VxGather list[TEX_BLOCK] __attribute__((aligned(16)));
    uint32_t n, i;

    for (n = part->first; n < part->first + part->count; n++) {
        uint8_t *in = memory, *out = memory + TEX_BLOCK_BYTES;
        TexPlace p;

        tex_block_place(&part->tex, n, &p);
        for (i = 0; i < p.src_rows; i++) {
            list[i] = (VxGather) { p.src_row, p.src + i * p.src_step };
        }
        vxio_gather(in, list, p.src_rows);
        tex_block(&part->tex, &p, in, 0, out, 0, sum);
        for (i = 0; i < p.dst_rows; i++) {
            list[i] = (VxGather) { p.dst_row, p.dst + i * p.dst_step };
        }
        vxio_spread(out, list, p.dst_rows);
    }
    if (part->count == 0) {
        const TexTail* t = &part->tail;
        uint8_t *in = memory, *out = memory + TEX_TAIL_IN;
        uint32_t* xs = (uint32_t*) (void*) (out + TEX_TAIL_OUT);

        // The game's textures are at multiples of 32 bytes, and as long.
        vxio_get(in, t->src, t->src_bytes);
        tex_tail(&part->tex, t, in, out, xs, xs + TEX_TAIL_SIDES / 8, sum);
        vxio_put(out, t->dst, (t->dst_bytes + 15) & ~15u);
    }
}

#ifdef __SPU__
#include <sys/spu_thread.h>

#include "jpeg_shared.h"

int jpeg_spu_step(uint32_t shared_ea, uint8_t* memory);
int list_spu_step(uint32_t shared_ea, uint8_t* memory);

static uint32_t line[32] __attribute__((aligned(128)));
static __typeof__(((TexShared*) 0)->worker[0]) mine;
_Static_assert(sizeof(mine) == 128, "layout");

// arg: the TexShared; the worker's number in the upper half.
int main(uint64_t arg)
{
    static uint8_t memory[JPEG_MEMORY > LIST_MEMORY ? JPEG_MEMORY : LIST_MEMORY] __attribute__((aligned(128)));
    const uint32_t shared_ea = (uint32_t) arg, worker = (uint32_t) (arg >> 32);
    const uint32_t mine_ea = shared_ea + __builtin_offsetof(TexShared, worker) + worker * sizeof(mine);

    spu_write_decrementer(0xFFFFFFFF);
    // The numbers go on where the programs before these ended.
    vxio_get(&mine, mine_ea, sizeof(mine));
    for (;;) {
        const TexShared* s = (const TexShared*) (void*) line;
        int any = 0;

        vxio_get(line, shared_ea, 128);
        if (s->lists != 0) {
            load_begin();
            while (list_spu_step(s->lists, memory)) {
                any = 1;
            }
            if (any) {
                load_end(&mine.load);
                vxio_put(&mine, mine_ea, sizeof(mine));
                continue;
            }
            load_clock.on = 0;
        }
        // Not before what was asked for until then is done.
        if (s->leave) {
            break;
        }
        if (s->jpeg != 0 && worker == 0) {
            jpeg_spu_step(s->jpeg, memory);
        }
        vxio_wait_us(20);
    }
    spu_thread_exit(0);
    return 0;
}
#endif
