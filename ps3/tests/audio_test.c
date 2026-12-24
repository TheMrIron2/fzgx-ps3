// Host test: the SDK's AX library over ps3/audio, with the audio program on a thread. One voice plays a tone while the
// game's sound callback is sometimes slow. The tone must come out whole: a buffer played twice or left out breaks it.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <dolphin/ax.h>
#include <ps3_dolphin.h>

#include "../os/intr.h"
#include "audio_host.h"
#include "test_host.h"

void ps3_audio_stats(u32 out[6]);
u32 ARInit(u32* stack, u32 entries);
u32 ARAlloc(u32 length);
void ARQInit(void);
void ARQPostRequest(ARQRequest* request, u32 owner, u32 type, u32 priority, u32 source, u32 dest, u32 length,
                    ARQCallback callback);
void AIInit(u8* stack);
void AXInit(void);
AXVPB* AXAcquireVoice(u32 priority, void (*callback)(void*), u32 context);
void AXSetVoiceState(AXVPB* voice, u16 state);
void AXSetVoiceSrcType(AXVPB* voice, u32 type);
void AXSetVoiceSrcRatio(AXVPB* voice, f32 ratio);
void AXSetVoiceAddr(AXVPB* voice, AXPBADDR* addr);
void AXRegisterCallback(void (*callback)(void));

#define PI 3.14159265358979
#define FREQ 440 // 11 waves in the 800 samples of the loop
#define SAMPLES 800
#define AMPLITUDE 0.9
#define VOLUME 0x4000 // 0.5
#define TIMEOUT_SECONDS 60
#define START 10 // the callback that starts the voice
#define PLAY_FRAMES (48000 * 4)

// What AX needs besides.
void OSRegisterVersion(const char* id) {}
void DCInvalidateRange(void* addr, u32 size) {}
void DCFlushRange(void* addr, u32 size) {}
void DCFlushRangeNoSync(void* addr, u32 size) {}

static u8 pcm16[SAMPLES * 2] __attribute__((aligned(32)));
static u32 ar_stack[4];
static AXVPB* voice;
static volatile int frame;

static void on_frame(void)
{
    int f = frame++;

    if (f == START) {
        AXSetVoiceState(voice, 1);
    }
    // Slower than the audio program, which has the next samples ready before AX names their buffer.
    if (f % 5 == 0) {
        usleep(3000);
    }
}

int main(void)
{
    double c = 2 * cos(2 * PI * FREQ / 48000), sum = 0, want = AMPLITUDE * VOLUME / 32768.0 / sqrt(2.0), level;
    AXPBADDR addr;
    ARQRequest req;
    time_t start = time(NULL);
    u32 aram, i, first, breaks = 0, stats[6];
    BOOL interrupts;
    int ok;

    for (i = 0; i < SAMPLES; i++) {
        s16 v = (s16) lround(AMPLITUDE * 32767 * sin(2 * PI * FREQ * i / 32000));

        pcm16[2 * i] = (u8) (v >> 8);
        pcm16[2 * i + 1] = (u8) v;
    }
    ps3_intr_init();
    ARInit(ar_stack, 4);
    ARQInit();
    AIInit(NULL);
    AXInit();
    aram = ARAlloc(sizeof(pcm16));
    ARQPostRequest(&req, 0, 0, 1, (u32) (uintptr_t) pcm16, aram, sizeof(pcm16), NULL);
    aram /= 2;

    // As the game does: AX's interrupt copies the fields that sync names and then clears it. It is a thread here, and
    // one that came between would lose a field.
    interrupts = OSDisableInterrupts();
    voice = AXAcquireVoice(15, NULL, 0);
    addr.loopFlag = 1;
    addr.format = 0x0A;
    addr.loopAddressHi = addr.currentAddressHi = (u16) (aram >> 16);
    addr.loopAddressLo = addr.currentAddressLo = (u16) aram;
    addr.endAddressHi = (u16) ((aram + SAMPLES - 1) >> 16);
    addr.endAddressLo = (u16) (aram + SAMPLES - 1);
    AXSetVoiceAddr(voice, &addr);
    AXSetVoiceSrcType(voice, 1);
    AXSetVoiceSrcRatio(voice, 1.0f);
    memset(&voice->pb.mix, 0, sizeof(voice->pb.mix));
    voice->pb.mix.vL = VOLUME;
    voice->pb.mixerCtrl = 1; // left only
    voice->pb.ve.currentVolume = 0x7FFF;
    voice->sync |= AX_SYNC_FLAG_COPYAXPBMIX | AX_SYNC_FLAG_COPYMXRCTRL | AX_SYNC_FLAG_COPYVOL;
    OSRestoreInterrupts(interrupts);
    AXRegisterCallback(on_frame);

    while (host_captured < PLAY_FRAMES + 48000) {
        if (time(NULL) - start > TIMEOUT_SECONDS) {
            printf("timeout: %u frames played\nFAIL\n", host_captured);
            return 1;
        }
        usleep(10000);
    }
    ps3_audio_stats(stats);
    for (first = 0; first < 48000 && fabsf(host_capture[2 * first]) < 0.01f; first++) {
    }
    first += 480;
    // Each sample of a sine follows from the two before it. The converter to 48 kHz stays within the limit.
    for (i = first; i < first + PLAY_FRAMES - 48000; i++) {
        const float* x = &host_capture[2 * i];

        sum += x[0] * x[0];
        breaks += fabs(x[0] - c * x[-2] + x[-4]) > 0.01;
    }
    level = sqrt(sum / (PLAY_FRAMES - 48000));
    ok = breaks == 0 && fabs(level - want) < want * 0.02 && stats[2] == 0 && stats[3] == 0;
    printf("AX: %d callbacks, %u lists, %u periods, %u silent, %u bad, %u waits for a buffer, %u overtaken; tone level %.4f of %.4f\n",
           frame, stats[0], stats[1], stats[2], stats[3], stats[4], stats[5], level, want);
    printf("%s: %u breaks in the tone\n", ok ? "PASS" : "FAIL", breaks);
    return !ok;
}
