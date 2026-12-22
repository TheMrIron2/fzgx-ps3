#ifndef TYPES_H
#define TYPES_H

typedef signed char s8;
typedef signed short s16;
/* MWCC types the retail code with long: int gives different register allocation
 * (measured 2026-11-28, 117 objects change). Other compilers get int so the
 * 32-bit types stay 32-bit on LP64 targets. */
#ifdef __MWERKS__
typedef signed long s32;
typedef unsigned long u32;
#else
typedef signed int s32;
typedef unsigned int u32;
#endif
typedef signed long long s64;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long long u64;
typedef float f32;
typedef double f64;
typedef int BOOL;

#ifdef __MWERKS__
typedef unsigned long size_t;
typedef unsigned long uintptr_t;
typedef signed long intptr_t;
#elif defined(__SIZE_TYPE__) && defined(__UINTPTR_TYPE__) && defined(__INTPTR_TYPE__)
/* Bionic's <stdint.h> also brings in wchar_t, which conflicts with MSL. */
typedef __SIZE_TYPE__ size_t;
typedef __UINTPTR_TYPE__ uintptr_t;
typedef __INTPTR_TYPE__ intptr_t;
#else
#include <stddef.h>
#include <stdint.h>
#endif

#ifndef NULL
#define NULL ((void *)0)
#endif
#define TRUE 1
#define FALSE 0

#ifdef __MWERKS__
#define AT_ADDRESS(addr) : (addr)
#define FZGX_SECTION(s) __declspec(section s)
#define FZGX_WEAK __declspec(weak)
#else
#define AT_ADDRESS(addr)
#define FZGX_SECTION(s)
#define FZGX_WEAK
#endif

/* A float that can be negative, to u32. The original's compiler gives 0 below 0 and 0xFFFFFFFF from 2^32 up; GCC keeps the
   low 32 bits of a 64-bit integer. */
#ifdef TARGET_PS3
static inline u32 ps3_f32_to_u32(f64 x) {
    return x < 0.0 ? 0u : !(x < 4294967296.0) ? 0xFFFFFFFFu : (u32)x;
}
#define F32_TO_U32(x) ps3_f32_to_u32(x)
#else
#define F32_TO_U32(x) (x)
#endif

/* A pointer field of a structure whose GameCube layout matters: 4 bytes on the PS3 too. Only ps3dev's GCC has 4-byte
   pointers; the PS3 port's host tests compile this header with another GCC, and get an integer. */
#if !defined(TARGET_PS3)
#define PTR32(T, name) T *name
#elif defined(__lv2ppu__)
#define PTR32(T, name) T *name __attribute__((mode(SI)))
#else
#define PTR32(T, name) u32 name
#endif
/* The same for a pointer to a function: FN_PTR32(void, name, (void)). */
#if defined(TARGET_PS3) && defined(__lv2ppu__)
#define FN_PTR32(R, name, args) R(*name) args __attribute__((mode(SI)))
#else
#define FN_PTR32(R, name, args) R(*name) args
#endif
#ifdef TARGET_PS3
#define PS3_ASSERT_SIZE(T, size) _Static_assert(sizeof(T) == (size), #T " has another size than on the GameCube")
#else
#define PS3_ASSERT_SIZE(T, size)
#endif

#endif
