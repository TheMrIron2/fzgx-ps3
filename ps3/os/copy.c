// See copy.h.
#include "copy.h"

#include <altivec.h>
#include <stdint.h>
#include <string.h>

void ps3_copy(void* dst, const void* src, size_t n)
{
    uint8_t* d = dst;
    const uint8_t* s = src;

    if (n >= 512) {
        const size_t before = -(uintptr_t) d & 127;
        const uint32_t within = (uintptr_t) (s + before) & 15;
        uint8_t bytes[16] __attribute__((aligned(16)));
        __vector unsigned char order;
        uint32_t i;

        for (i = 0; i < 16; i++) {
            bytes[i] = (uint8_t) (within + i);
        }
        order = vec_ld(0, bytes);

        memcpy(d, s, before);
        d += before;
        s += before;
        n -= before;
        // Lines of d are written whole and not read first. Of s, only the 16 bytes that hold a wanted one are read.
        for (; n >= 128; n -= 128, d += 128, s += 128) {
            __vector unsigned char v0, v1, v2, v3, v4, v5, v6, v7, v8;

            __asm__ volatile("dcbt 0,%0\n\tdcbz 0,%1" ::"r"(s + 1024), "r"(d) : "memory");
            v0 = vec_ld(0, s);
            v1 = vec_ld(16, s);
            v2 = vec_ld(32, s);
            v3 = vec_ld(48, s);
            v4 = vec_ld(64, s);
            v5 = vec_ld(80, s);
            v6 = vec_ld(96, s);
            v7 = vec_ld(112, s);
            if (within != 0) {
                v8 = vec_ld(127, s);
                v0 = vec_perm(v0, v1, order);
                v1 = vec_perm(v1, v2, order);
                v2 = vec_perm(v2, v3, order);
                v3 = vec_perm(v3, v4, order);
                v4 = vec_perm(v4, v5, order);
                v5 = vec_perm(v5, v6, order);
                v6 = vec_perm(v6, v7, order);
                v7 = vec_perm(v7, v8, order);
            }
            vec_st(v0, 0, d);
            vec_st(v1, 16, d);
            vec_st(v2, 32, d);
            vec_st(v3, 48, d);
            vec_st(v4, 64, d);
            vec_st(v5, 80, d);
            vec_st(v6, 96, d);
            vec_st(v7, 112, d);
        }
    }
    memcpy(d, s, n);
}
