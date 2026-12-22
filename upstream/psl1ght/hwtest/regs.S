/* int regs_test(setjmp, longjmp, jmp_buf, const void *in, void *out): fills r14 to r30, f14 to f31 and v20 to v31 from in,
   calls setjmp, clears them, calls longjmp, and writes what came back to out. The result is longjmp's value, 7.
   in and out hold 18 doublewords for the r registers (the last is not used), 18 for f, then 12 vectors: 480 bytes. */
#define FRAME 832
#define SAVED 224 /* the caller's registers, in the layout of in and out */
#define ARGS 768  /* longjmp, jmp_buf, out */

    .macro call desc
    std     2, 40(1)
    ld      0, 0(\desc)
    ld      2, 8(\desc)
    mtctr   0
    bctrl
    ld      2, 40(1)
    .endm

    .macro all op, fop, vop, base
    .irp n, 14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    \op     \n, (\n-14)*8(\base)
    .endr
    .irp n, 14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    \fop    \n, (\n+4)*8(\base)
    .endr
    .irp n, 20,21,22,23,24,25,26,27,28,29,30,31
    li      0, 288+(\n-20)*16
    \vop    \n, \base, 0
    .endr
    .endm

    .section ".opd", "aw"
    .align  3
    .globl  regs_test
regs_test:
    .quad   .regs_test, .TOC.@tocbase, 0
    .text
    .globl  .regs_test
    .type   .regs_test, @function
.regs_test:
    mflr    0
    std     0, 16(1)
    stdu    1, -FRAME(1)
    addi    12, 1, SAVED
    all     std, stfd, stvx, 12
    std     4, ARGS(1)
    std     5, ARGS+8(1)
    std     7, ARGS+16(1)
    mr      11, 3
    mr      12, 6
    all     ld, lfd, lvx, 12
    ld      3, ARGS+8(1)
    call    11
    cmpdi   3, 0
    bne     1f
    addi    12, 1, SAVED
    .irp n, 14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    li      \n, -1
    .endr
    .irp n, 14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    lfd     \n, SAVED(1)
    .endr
    .irp n, 20,21,22,23,24,25,26,27,28,29,30,31
    vspltisw \n, -1
    .endr
    ld      11, ARGS(1)
    ld      3, ARGS+8(1)
    li      4, 7
    call    11
1:
    ld      12, ARGS+16(1)
    all     std, stfd, stvx, 12
    addi    12, 1, SAVED
    all     ld, lfd, lvx, 12
    addi    1, 1, FRAME
    ld      0, 16(1)
    mtlr    0
    blr
