// What the vertex program (vxspu.c), the command reader (fespu.c) and the picture decoder (jpegspu.c) need from where they
// run: an SPU (vxspu_cell.c), or a thread in the host builds (tests/vxspu_host.c). Each call waits until its transfer is done.
#ifndef PS3_GX_VXSPU_IO_H
#define PS3_GX_VXSPU_IO_H

#include <stdint.h>

// One window of a gather: the MFC list element's layout (size below 32 KB, then the address).
typedef struct VxGather {
    uint32_t size;
    uint32_t ea;
} VxGather;

// 16-byte aligned addresses, sizes a multiple of 16; larger than 16 KB is split.
void vxio_get(void* ls, uint32_t ea, uint32_t size);
void vxio_put(const void* ls, uint32_t ea, uint32_t size);
// Begins a transfer into the SPU, of up to 16 KB. vxio_finish waits for all of them; so does each of the others.
void vxio_start(void* ls, uint32_t ea, uint32_t size);
void vxio_finish(void);
// The n windows of list, one after the other from ls; at most 2048.
void vxio_gather(void* ls, const VxGather* list, uint32_t n);
// The other way round.
void vxio_spread(const void* ls, const VxGather* list, uint32_t n);
void vxio_wait_us(uint32_t us);

// The program; shared_ea is the VxShared block's address.
void vx_spu_main(uint32_t shared_ea);
// What waits in its queue, up to a window of it; 0 when nothing did. The audio program calls this.
int vx_spu_step(uint32_t shared_ea);
// The same for the FeShared block.
void fe_spu_main(uint32_t shared_ea);
// And for the JpegShared block.
void jpeg_spu_main(uint32_t shared_ea);

#endif
