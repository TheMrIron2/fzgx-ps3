#include "types.h"

#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_SetAdjsfreqFlg(void *handle, u32 value);
#else
extern u32 AXRNA_SetAdjsfreqFlg(void);
#endif
extern u32 AXRNA_SetStmHdInfo(void);
extern u32 AXRNA_DiscardData(void);
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_SetBitPerSmpl(void *handle, u32 value);
#else
extern u32 AXRNA_SetBitPerSmpl(void);
#endif
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_SetOutPan(void *handle, s32 channel, s32 pan);
#else
extern u32 AXRNA_SetOutPan(void);
#endif
struct AXRNAHandle;
extern void AXRNA_SetOutVol(struct AXRNAHandle *, s32);
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_SetSfreq(void *handle, s32 rate);
#else
extern u32 AXRNA_SetSfreq(void);
#endif
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_SetNumChan(void *handle, u8 value);
#else
extern u32 AXRNA_SetNumChan(void);
#endif
extern u32 AXRNA_ExecServer(void);
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern u32 AXRNA_GetNumRoom(void *handle);
#else
extern u32 AXRNA_GetNumRoom(void);
#endif
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern s32 AXRNA_GetNumData(void *handle);
#else
extern u32 AXRNA_GetNumData(void);
#endif
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_SetPlaySw(void *handle, s32 enabled);
#else
extern u32 AXRNA_SetPlaySw();
#endif
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_SetTransSw(void *handle, s32 enabled);
#else
extern u32 AXRNA_SetTransSw();
#endif
extern u32 AXRNA_Destroy(u32);
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void *AXRNA_Create(void *inputs, s32 max_channels, void *work);
#else
extern u32 AXRNA_Create(void);
#endif
#ifdef TARGET_PS3 /* the original leaves the arguments in their registers */
extern void AXRNA_EntryErrFunc(void *callback, void *object);
#else
extern u32 AXRNA_EntryErrFunc(void);
#endif
extern u32 AXRNA_Finish(void);
extern u32 AXRNA_Init(void);

#ifdef TARGET_PS3
void ADXRNA_SetAdjsfreqFlg(void *handle, u32 value) {
    AXRNA_SetAdjsfreqFlg(handle, value);
}
#else
void ADXRNA_SetAdjsfreqFlg(void) {
    AXRNA_SetAdjsfreqFlg();
}
#endif

s32 ADXRNA_SetStmHdInfo(void) {
    AXRNA_SetStmHdInfo();
    return 0;
}

// ADXRNA_SetTotalNumSmpl: empty in retail (single blr).
void ADXRNA_SetTotalNumSmpl(void) {
}

#ifdef TARGET_PS3 /* the caller uses the callee's result, which the original leaves in r3 */
s32 ADXRNA_DiscardData(void *handle, s32 samples) {
    return AXRNA_DiscardData();
}
#else
void ADXRNA_DiscardData(void) {
    AXRNA_DiscardData();
}
#endif

#ifdef TARGET_PS3
void ADXRNA_SetBitPerSmpl(void *handle, u32 value) {
    AXRNA_SetBitPerSmpl(handle, value);
}
#else
void ADXRNA_SetBitPerSmpl(void) {
    AXRNA_SetBitPerSmpl();
}
#endif

#ifdef TARGET_PS3
void ADXRNA_SetOutPan(void *handle, s32 channel, s32 pan) {
    AXRNA_SetOutPan(handle, channel, pan);
}
#else
void ADXRNA_SetOutPan(void) {
    AXRNA_SetOutPan();
}
#endif

void ADXRNA_SetOutVol(struct AXRNAHandle *handle, s32 value) {
    AXRNA_SetOutVol(handle, value);
}

#ifdef TARGET_PS3
void ADXRNA_SetSfreq(void *handle, s32 rate) {
    AXRNA_SetSfreq(handle, rate);
}
#else
void ADXRNA_SetSfreq(void) {
    AXRNA_SetSfreq();
}
#endif

#ifdef TARGET_PS3
void ADXRNA_SetNumChan(void *handle, u8 value) {
    AXRNA_SetNumChan(handle, value);
}
#else
void ADXRNA_SetNumChan(void) {
    AXRNA_SetNumChan();
}
#endif

void ADXRNA_ExecServer(void) {
    AXRNA_ExecServer();
}

#ifdef TARGET_PS3
u32 ADXRNA_GetNumRoom(void *handle) {
    return AXRNA_GetNumRoom(handle);
}
#else
void ADXRNA_GetNumRoom(void) {
    AXRNA_GetNumRoom();
}
#endif

#ifdef TARGET_PS3
s32 ADXRNA_GetNumData(void *handle) {
    return AXRNA_GetNumData(handle);
}
#else
void ADXRNA_GetNumData(void) {
    AXRNA_GetNumData();
}
#endif

#ifdef TARGET_PS3
void ADXRNA_SetPlaySw(void *handle, s32 enabled) {
    AXRNA_SetPlaySw(handle, enabled);
}
#else
void ADXRNA_SetPlaySw(void) {
    AXRNA_SetPlaySw();
}
#endif

#ifdef TARGET_PS3
void ADXRNA_SetTransSw(void *handle, s32 enabled) {
    AXRNA_SetTransSw(handle, enabled);
}
#else
void ADXRNA_SetTransSw(void) {
    AXRNA_SetTransSw();
}
#endif

void ADXRNA_Destroy(u32 arg0) {
#ifdef TARGET_PS3
    AXRNA_SetPlaySw((void *)(unsigned long)arg0, 0);
    AXRNA_SetTransSw((void *)(unsigned long)arg0, 0);
#else
    AXRNA_SetPlaySw(arg0, 0);
    AXRNA_SetTransSw(arg0, 0);
#endif
    AXRNA_Destroy(arg0);
}

#ifdef TARGET_PS3
void *ADXRNA_Create(void *inputs, s32 max_channels, void *work) {
    return AXRNA_Create(inputs, max_channels, work);
}
#else
void ADXRNA_Create(void) {
    AXRNA_Create();
}
#endif

#ifdef TARGET_PS3
void ADXRNA_EntryErrFunc(void *callback, void *object) {
    AXRNA_EntryErrFunc(callback, object);
}
#else
void ADXRNA_EntryErrFunc(void) {
    AXRNA_EntryErrFunc();
}
#endif

void ADXRNA_Finish(void) {
    AXRNA_Finish();
}

void ADXRNA_Init(void) {
    AXRNA_Init();
}
