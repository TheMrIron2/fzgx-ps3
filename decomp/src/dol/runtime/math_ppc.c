#include "types.h"


/* --- dol/powf.c --- */
/* --- dol/powf.c --- */
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern f64 pow(f64, f64);

f32 powf(f32 x, f32 y) {
    return pow(x, y);
}
#else
extern f64 pow(void);

f32 powf(f32 arg0) {
    return pow();
}
#endif

/* --- dol/tanf.c --- */
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern f64 tan(f64);

f32 tanf(f32 x) {
    return (f32)tan(x);
}
#else
extern f64 tan(void);

f32 tanf(void) {
    return (f32)(tan());
}
#endif

/* --- dol/sinf.c --- */
extern f64 sin(f32);

f32 sinf(f32 arg0) {
    u32 t0;
    return (f32)(sin(arg0));
}

/* --- dol/cosf.c --- */
extern f64 fn_80087E80(f32);

f32 cosf(f32 arg0) {
    u32 t0;
    return (f32)(fn_80087E80(arg0));
}
