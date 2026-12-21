#include "types.h"


/* --- dol/tan.c --- */
extern f64 lbl_801A78F8;
extern f64 __kernel_tan(u32, f64, f64);
extern u32 __ieee754_rem_pio2(f64, f64 *);

f64 tan(f64 value);

/* --- dol/acos.c --- */
extern u32 __ieee754_acos(void);

void acos(void);

/* --- dol/log.c --- */
extern u32 __ieee754_log(void);

void log(void);

/* --- dol/log10.c --- */
#ifdef TARGET_PS3 /* the GameCube passes the registers through */
extern f64 __ieee754_log10(f64 x);

f64 log10(f64 x) {
    return __ieee754_log10(x);
}
#else
extern u32 __ieee754_log10(void);

void log10(void) {
    __ieee754_log10();
}
#endif
