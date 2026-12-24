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
#ifdef TARGET_PS3 /* the GameCube passes the registers through */
extern f64 __ieee754_log(f64 x);

f64 log(f64 x) {
    return __ieee754_log(x);
}
#else
extern u32 __ieee754_log(void);

void log(void) {
    __ieee754_log();
}
#endif
