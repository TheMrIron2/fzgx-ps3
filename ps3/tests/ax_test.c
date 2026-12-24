// Host test: the port's mixer (audio/ax_spu.c) beside the game's own mixer program, which tests/dsp.c interprets. Both get
// the same random voices, effect buffers and command lists; every buffer and voice must come out the same, bit for bit.
#include <malloc.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../audio/ax_spu.c"
#include "dsp.h"

extern uint16_t axDspSlave[], axDspSlaveLength;

#define VOICES 6
#define VOICE_BYTES 0xEC // sizeof(AXPB) of the USA version

// What the game's AX library has in main memory. Each program gets one of its own.
#define DMA32 __attribute__((aligned(32))) // as the GameCube's DMA needs
typedef struct World {
    uint16_t list[384] DMA32;
    uint16_t studio[32] DMA32;
    uint8_t pb[VOICES][VOICE_BYTES] DMA32;
    int16_t itd[VOICES][32] DMA32;
    uint16_t updates[VOICES][128] DMA32;
    int32_t aux[2][2][3 * 160] DMA32;
    int32_t dpl2[6][160] DMA32;
    int32_t surround[160] DMA32;
    int16_t out[320] DMA32;
    uint16_t compressor[3360] DMA32;
} World;

static World* worlds; // the original's, the port's
static uint8_t* aram;
static uint16_t rom[0x800];
static int rand_state = 1;

static int rnd(int n)
{
    rand_state = (int) ((uint32_t) rand_state * 1103515245u + 12345u);
    return (int) (((uint32_t) rand_state >> 8) % (uint32_t) n);
}

static void check(uint64_t ea, const void* ls, uint32_t size)
{
    if ((ea & 15) || ((uintptr_t) ls & 15) || (size & 15) || size == 0 || size > 0x4000) {
        printf("DMA breaks the SPU's rules: ea %llx ls %p size %u\n", (unsigned long long) ea, ls, size);
        exit(1);
    }
}

void io_get(void* ls, uint64_t ea, uint32_t size)
{
    check(ea, ls, size);
    memcpy(ls, (void*) (uintptr_t) ea, size);
}

void io_put(const void* ls, uint64_t ea, uint32_t size)
{
    check(ea, ls, size);
    memcpy((void*) (uintptr_t) ea, ls, size);
}

int io_mail_count(void) { return 0; }
uint32_t io_mail_read(void) { return 0; }
void io_event(uint32_t code) {}
void io_other(uint32_t ea) {}

void io_wait_us(uint32_t us) {}

static uint32_t at(const void* p)
{
    return (uint32_t) (uintptr_t) p;
}

static void put32(uint16_t* p, uint32_t v)
{
    p[0] = (uint16_t) (v >> 16);
    p[1] = (uint16_t) v;
}

enum { F_SRC = 1, F_FORMAT = 2, F_LOOP = 4, F_MIX = 8, F_ITD = 16, F_UPDATE = 32, F_COMP = 64, F_LOUD = 128, F_AUX = 256, F_DPL2 = 512, F_DPOP = 1024 };

static void new_voice(World* w, int v, int features)
{
    Pb* pb = (Pb*) w->pb[v];
    uint16_t* p = (uint16_t*) pb;
    int fmt = features & F_FORMAT ? rnd(3) : 1;
    int samples = 100 + rnd(3000);
    uint32_t base = (uint32_t) (0x10000 + rnd(0xE00000)) & ~31u;
    uint32_t start, end, loop;
    unsigned i;

    memset(pb, 0, VOICE_BYTES);
    put32(p, v + 1 < VOICES ? at(w->pb[v + 1]) : 0);
    put32(p + 2, at(pb));
    pb->src_type = features & F_SRC ? (uint16_t) (1 + rnd(2)) : 1;
    pb->mixer_control = features & F_MIX ? (uint16_t) rnd(features & F_DPL2 ? 0x8000 : 0x4000) : 3;
    pb->running = rnd(8) != 0 || v == 0; // one voice always plays: before the first, the original's delay is not set up
    pb->is_stream = (uint16_t) (features & F_LOOP ? rnd(2) : 0);
    for (i = 0; i < sizeof(pb->mixer) / 4; i++) {
        uint16_t* m = (uint16_t*) &pb->mixer + 2 * i;
        m[0] = (uint16_t) rnd(features & F_LOUD ? 0x10000 : 0x4000);
        m[1] = (uint16_t) (rnd(41) - 20);
    }
    if (features & F_ITD) {
        pb->itd.on = (uint16_t) rnd(2);
        pb->itd.shift_left = (uint16_t) rnd(32);
        pb->itd.shift_right = (uint16_t) rnd(32);
        pb->itd.target_left = (uint16_t) rnd(32);
        pb->itd.target_right = (uint16_t) rnd(32);
        for (i = 0; i < 32; i++) {
            w->itd[v][i] = (int16_t) (rnd(0x8000) - 0x4000);
        }
    }
    put32(&pb->itd.buffer_hi, at(w->itd[v]));
    put32(p + (offsetof(Pb, updates.data_hi) / 2), at(w->updates[v]));
    pb->vol_env.cur_volume = (uint16_t) rnd(0x8000);
    pb->vol_env.cur_volume_delta = (int16_t) (rnd(41) - 20);
    if (pb->vol_env.cur_volume < 160 * 20) {
        pb->vol_env.cur_volume_delta = (int16_t) abs(pb->vol_env.cur_volume_delta);
    } else if (pb->vol_env.cur_volume > 0x7FFF - 160 * 20) {
        pb->vol_env.cur_volume_delta = (int16_t) -abs(pb->vol_env.cur_volume_delta);
    }
    if (fmt == 0) { // the unit is half a byte; each 16 have a header of two
        start = base * 2 + 2;
        end = base * 2 + (uint32_t) (samples / 14 * 16 + 2 + samples % 14);
        loop = base * 2 + (uint32_t) (rnd(samples / 14) * 16 + 2 + rnd(14));
        pb->audio_addr.sample_format = FORMAT_ADPCM;
        for (i = 0; i < 16; i++) {
            pb->adpcm.coefs[i] = (int16_t) (i & 1 ? rnd(0x600) - 0x700 : rnd(0x1000) - 0x100);
        }
        pb->adpcm.pred_scale = aram[start >> 4 << 3];
        pb->adpcm_loop.pred_scale = aram[loop >> 4 << 3];
        pb->adpcm_loop.yn1 = (int16_t) rnd(0x1000);
        pb->adpcm_loop.yn2 = (int16_t) rnd(0x1000);
    } else {
        start = fmt == 1 ? base / 2 : base;
        end = start + (uint32_t) samples;
        loop = start + (uint32_t) rnd(samples);
        pb->audio_addr.sample_format = fmt == 1 ? FORMAT_PCM16 : FORMAT_PCM8;
        pb->adpcm.gain = fmt == 1 ? 0x800 : 0x100;
    }
    pb->audio_addr.looping = (uint16_t) (features & F_LOOP ? rnd(2) : 1);
    put32(&pb->audio_addr.loop_addr_hi, loop);
    put32(&pb->audio_addr.end_addr_hi, end);
    put32(&pb->audio_addr.cur_addr_hi, start);
    put32(&pb->src.ratio_hi, (uint32_t) (rnd(4) == 0 ? 0x10000 : 0x1000 + rnd(0x3F000)));
    pb->src.cur_addr_frac = (uint16_t) rnd(0x10000);
    for (i = 0; i < 4; i++) {
        pb->src.last_samples[i] = (int16_t) (rnd(0x10000) - 0x8000);
    }
}

static void new_updates(World* w, int v)
{
    Pb* pb = (Pb*) w->pb[v];
    int n = 0;
    int ms;

    for (ms = 0; ms < 5; ms++) {
        int count = rnd(3);
        int i;
        pb->updates.num_updates[ms] = (uint16_t) count;
        for (i = 0; i < count; i++, n++) {
            static const uint16_t words[] = { offsetof(Pb, mixer.left) / 2, offsetof(Pb, mixer.auxA_left) / 2,
                                              offsetof(Pb, src.ratio_lo) / 2, offsetof(Pb, running) / 2, offsetof(Pb, vol_env.cur_volume) / 2 };
            int k = rnd(5);
            w->updates[v][2 * n] = words[k];
            w->updates[v][2 * n + 1] = (uint16_t) (k == 3 ? rnd(4) != 0 || v == 0 : rnd(0x4000));
        }
    }
}

static void new_list(World* w, int features)
{
    uint16_t* p = w->list;

#define ADDR(a) (put32(p, at(a)), p += 2)
    *p++ = CMD_SETUP;
    ADDR(w->studio);
    if (features & F_DPL2) {
        *p++ = CMD_PB_ADDR;
        ADDR(w->pb);
        *p++ = CMD_PROCESS;
        *p++ = CMD_SEND_AUX_AND_MIX;
        ADDR(w->aux[0][0]);
        ADDR(w->dpl2[0]);
        ADDR(w->dpl2[1]);
        ADDR(w->dpl2[2]);
        ADDR(w->dpl2[3]);
        ADDR(w->dpl2[4]);
        *p++ = CMD_MIX_AUXB_LR;
        ADDR(w->aux[1][0]);
        ADDR(w->aux[1][1]);
    } else {
        *p++ = rnd(4) == 0 ? CMD_SET_OPPOSITE_LR : CMD_SET_LR;
        ADDR(w->surround);
        *p++ = CMD_PB_ADDR;
        ADDR(w->pb);
        *p++ = CMD_PROCESS;
        if (features & F_AUX) {
            *p++ = CMD_MIX_AUXA;
            ADDR(w->aux[0][0]);
            ADDR(w->aux[0][1]);
            *p++ = CMD_MIX_AUXB;
            ADDR(w->aux[1][0]);
            ADDR(w->aux[1][1]);
        }
    }
    if (features & F_COMP) {
        *p++ = 0x12;
        *p++ = 0x8000;
        *p++ = 10;
        ADDR(w->compressor);
    }
    *p++ = CMD_OUTPUT;
    ADDR(w->surround);
    ADDR(w->out);
    *p++ = CMD_END;
}

// The names of the fields for a difference.
static const char* where(size_t byte, char* buf)
{
#define PART(f)                                                                                    \
    if (byte >= offsetof(World, f) && byte < offsetof(World, f) + sizeof(((World*) 0)->f)) {       \
        sprintf(buf, #f " + %u", (unsigned) (byte - offsetof(World, f)));                          \
        return buf;                                                                                \
    }
    if (byte >= offsetof(World, pb) && byte < offsetof(World, pb) + sizeof(worlds->pb)) {
        size_t o = byte - offsetof(World, pb);
        sprintf(buf, "voice %u word %u", (unsigned) (o / VOICE_BYTES), (unsigned) (o % VOICE_BYTES / 2));
        return buf;
    }
    PART(list) PART(studio) PART(itd) PART(updates) PART(aux) PART(dpl2) PART(surround) PART(out) PART(compressor)
    return "?";
}

// The two differ in the addresses of their own memory only.
static int compare(int frame)
{
    const uint16_t* a = (const uint16_t*) &worlds[0];
    const uint16_t* b = (const uint16_t*) &worlds[1];
    char buf[80];
    int bad = 0;
    size_t i;

    for (i = 0; i < sizeof(World) / 2; i++) {
        size_t byte = i * 2;
        if (a[i] == b[i] || byte < offsetof(World, studio)) {
            continue;
        }
        if (byte >= offsetof(World, pb) && byte < offsetof(World, pb) + sizeof(worlds->pb)) {
            size_t word = (byte - offsetof(World, pb)) % VOICE_BYTES / 2;
            // The original's linear type leaves whatever is in memory in the two samples that it does not use.
            if (word == offsetof(Pb, src.last_samples) / 2 || word == offsetof(Pb, src.last_samples) / 2 + 1) {
                continue;
            }
            if (word < 4 || word == offsetof(Pb, itd) / 2 + 1 || word == offsetof(Pb, itd) / 2 + 2 ||
                word == offsetof(Pb, updates.data_hi) / 2 || word == offsetof(Pb, updates.data_lo) / 2) {
                continue;
            }
        }
        if (bad++ < 6) {
            printf("  frame %d: %s: original %04x, port %04x\n", frame, where(byte, buf), a[i], b[i]);
        }
    }
    return bad;
}

static int run_case(int seed, int features, int frames)
{
    int f, i, v;

    dsp_start(axDspSlave, axDspSlaveLength / 2, 0x10, aram, rom);
    dsp_run();
    compressor_pos = 0;
    for (f = 0; f < frames; f++) {
        for (i = 0; i < 2; i++) {
            World* w = &worlds[i];
            rand_state = seed * 1000 + f;
            if (f == 0) {
                memset(w, 0, sizeof(*w));
                for (v = 0; v < VOICES; v++) {
                    new_voice(w, v, features);
                }
                for (v = 0; v < 3360; v++) {
                    w->compressor[v] = (uint16_t) (0x5000 + (v * 37 & 0x2FFF));
                }
                for (v = 0; v < 3 * 160; v++) {
                    w->aux[0][1][v] = rnd(0x10000) - 0x8000;
                    w->aux[1][1][v] = rnd(0x10000) - 0x8000;
                    w->dpl2[1 + v / 160][v % 160] = rnd(0x10000) - 0x8000;
                }
            }
            for (v = 0; v < 9 && (features & F_DPOP); v++) {
                put32(w->studio + 3 * v, (uint32_t) (rnd(4) ? rnd(0x8000) - 0x4000 : 0));
                w->studio[3 * v + 2] = (uint16_t) (rnd(41) - 20);
            }
            for (v = 0; v < VOICES && (features & F_UPDATE); v++) {
                new_updates(w, v);
            }
            new_list(w, features);
        }
        dsp_mail(0xBABE0180);
        dsp_mail(at(worlds[0].list));
        if (dsp_last_mail != 0xDCD10002) {
            printf("  the original's mail is %08x\n", dsp_last_mail);
            return 1;
        }
        dsp_mail(0xCDD10003);
        run_cmdlist(at(worlds[1].list), 384);
        if (compare(f)) {
            return 1;
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    static const struct { const char* name; int features; } groups[] = {
        { "plain voices", 0 }, { "depop", F_DPOP }, { "loud", F_LOUD }, { "sample rates", F_SRC }, { "formats", F_FORMAT },
        { "loops and ends", F_LOOP | F_FORMAT }, { "mixer", F_MIX | F_LOUD | F_AUX }, { "updates", F_UPDATE }, { "delay", F_ITD },
        { "delay in all channels", F_ITD | F_MIX | F_AUX }, { "compressor", F_COMP | F_LOUD }, { "Pro Logic 2", F_DPL2 | F_MIX | F_ITD },
        { "all", F_SRC | F_FORMAT | F_LOOP | F_MIX | F_ITD | F_UPDATE | F_COMP | F_LOUD | F_AUX | F_DPOP },
    };
    int cases = argc > 1 ? atoi(argv[1]) : 40;
    int failed = 0;
    unsigned g;
    int i;

    aram = memalign(128, AX_ARAM_SIZE);
    worlds = memalign(128, 2 * sizeof(World));
    for (i = 0; i < AX_ARAM_SIZE; i++) {
        // Any byte, with ADPCM headers that do not run off the scale.
        aram[i] = (uint8_t) (i % 8 == 0 ? rnd(8) << 4 | rnd(11) : rnd(256));
    }
    shared.aram_ea = (uint64_t) (uintptr_t) aram;
    for (g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
        int bad = 0;
        if (argc > 2 && atoi(argv[2]) != (int) g) {
            continue;
        }
        for (i = 0; i < cases; i++) {
            bad += run_case(i + 1, groups[g].features, 12);
            if (bad == 3) {
                break;
            }
        }
        printf("%-24s %s\n", groups[g].name, bad ? "DIFFERS" : "same");
        failed += bad != 0;
    }
    printf("%d cases of 12 frames in %u groups; the original ran %llu instructions\n", cases, g, (unsigned long long) dsp_steps);
    printf(failed ? "FAIL\n" : "PASS\n");
    return failed != 0;
}
