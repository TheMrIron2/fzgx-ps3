#include "types.h"


/* --- dol/adxgc_err_dvd.c --- */
extern u32 ADXERR_CallErrFunc1(u32, u32);

void adxgc_err_dvd(u32 arg0, u32 arg1);

/* --- dol/ADXGC_SetAdjsfreqFlg.c --- */
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void ADXRNA_SetAdjsfreqFlg(void *, u32);
#else
extern u32 ADXRNA_SetAdjsfreqFlg(u32);
#endif

struct fn_8004ED18_Arg0 {
    u8 pad_0[0xC];
    u32 unk_C;
};

#ifdef TARGET_PS3
void ADXGC_SetAdjsfreqFlg(struct fn_8004ED18_Arg0 *arg0, s32 enabled) {
    ADXRNA_SetAdjsfreqFlg((void *)(unsigned long)arg0->unk_C, enabled);
}
#else
void ADXGC_SetAdjsfreqFlg(struct fn_8004ED18_Arg0 *arg0) {
    ADXRNA_SetAdjsfreqFlg(arg0->unk_C);
}
#endif
