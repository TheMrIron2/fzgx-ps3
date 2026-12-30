// The conversion of a display list on a spare SPU, beside the textures (texspu.c).
#include "list_shared.h"

#include "vxspu_io.h"

#ifdef __SPU__
#define LOCAL static
#else
#define LOCAL static __thread
#endif

LOCAL uint32_t line[32] __attribute__((aligned(128)));
LOCAL ListJob job;
LOCAL ListDone done;

// The number of a job nobody has, or -1.
static int take(uint32_t shared_ea)
{
    uint32_t n;

#ifdef __SPU__
    do {
        mfc_getllar(line, shared_ea, 0, 0);
        mfc_read_atomic_status();
        spu_dsync();
        n = ((volatile uint32_t*) line)[1];
        if (n == ((volatile uint32_t*) line)[0]) {
            return -1;
        }
        line[1] = n + 1;
        spu_dsync();
        mfc_putllc(line, shared_ea, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
#else
    ListShared* s = (ListShared*) (uintptr_t) shared_ea;

    n = __atomic_load_n(&s->taken, __ATOMIC_ACQUIRE);
    do {
        if (n == __atomic_load_n(&s->head, __ATOMIC_ACQUIRE)) {
            return -1;
        }
    } while (!__atomic_compare_exchange_n(&s->taken, &n, n + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
#endif
    return (int) (n & 0x7FFFFFFF);
}

// Does one list. memory: LIST_MEMORY, 128-byte aligned.
int list_spu_step(uint32_t shared_ea, uint8_t* memory)
{
    uint8_t *in = memory, *out = memory + LIST_IN_MAX + 128;
    float(*at)[3] = (float(*)[3]) (void*) (out + LIST_OUT_MAX);
    uint32_t slot, off;
    int n;

    vxio_get(line, shared_ea, 128);
    if (line[0] == line[1] || (n = take(shared_ea)) < 0) {
        return 0;
    }
    slot = (uint32_t) n % LIST_JOBS;
    vxio_get(&job, shared_ea + __builtin_offsetof(ListShared, job) + slot * sizeof(job), sizeof(job));
    off = job.list_ea & 15;
    vxio_get(in, job.list_ea - off, (off + job.size + 15) & ~15u);
    // The padding too.
    memset(out, 0, job.bytes);
    done.bad = !list_convert(&job, in + off, out);
    done.look.has = 0;
    if (job.look && !done.bad) {
        list_look(&done.look, &job.shape, out, job.nverts, (const uint16_t*) (out + job.idx_at), job.nidx, at, LIST_VERTS_MAX);
    }
    vxio_put(out, job.out_ea, job.bytes);
    done.number = (uint32_t) n + 1;
    // The vertices are there before the number.
    vxio_put(&done, shared_ea + __builtin_offsetof(ListShared, done) + slot * sizeof(done), sizeof(done));
    return 1;
}
