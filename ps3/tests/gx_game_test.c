// Host test of the pipe writers that the game has as GameCube assembly (av/avdisp.c, av/gxutil.c), and of display list
// recording: each result is the bytes of a recorded list, against the bytes that the assembly stores.
#include <malloc.h>

#include "../gx/fifo.h"
#include "../gx/gp.h"
#include "../os/intr.h"
#include "../os/mem.h"
#include "gx_api.h"
#include "test_host.h"

void fn_80078344(void* list, u32 size);
void fn_80078884(u32 attributes, void* vertices, void* list, u32 count);
void fn_80078944(u32 attributes, void* vertices, void* list, u32 count);
void func_8008D6BC(u32 value);
void u_gxutil_upload_some_mtx(void* matrix, s32 id);
void fn_80072558(void);
void fn_800723B8(void* list, u32 size);
u32 fn_800723D8(void);

#define ARENA_SIZE (1 << 20)

static u8* arena;
static u8* list;
static u8 want[4096];
static u32 nwant;

static void w8(u8 v) { want[nwant++] = v; }
static void w16(u16 v) { w8(v >> 8), w8((u8) v); }
static void w32(u32 v) { w16(v >> 16), w16((u16) v); }

// The bytes that the lists use: byte i of the vertex data is a function of i alone.
static u8 data_at(u32 i) { return (u8) (i * 37 + (i >> 8) * 11 + 5); }

static void wdata(u32 at, u32 n)
{
    while (n-- != 0) {
        w8(data_at(at++));
    }
}

static void begin(void)
{
    memset(list, 0xEE, 4096);
    nwant = 0;
    fn_800723B8(list, 4096);
}

static void end(const char* what)
{
    u32 size = fn_800723D8(), i, bad = 0;

    for (i = 0; i < nwant; i++) {
        bad += list[i] != want[i];
    }
    for (; i < size; i++) {
        bad += list[i] != 0;
    }
    if (size != ((nwant + 32) & ~31u) || bad != 0 || list[size] != 0xEE) {
        printf("FAIL %s: size %u for %u bytes, %u wrong\n", what, size, nwant, bad);
        failures++;
    }
}

static void test_strips(void)
{
    static const u32 bits[4] = { 11, 13, 14, 15 }, packed_bits[4] = { 12, 13, 14, 15 };
    u8* vertices = arena;
    u32 mask, i, k;

    for (i = 0; i < 16 * 0x40; i++) {
        vertices[i] = data_at(i);
    }
    for (mask = 0; mask < 16; mask++) {
        // Two strips, of 3 vertices and 1; the count takes their lengths and offsets.
        static const u32 offsets[6] = { 3, 0x40, 0x3C0, 0, 1, 0x100 };
        u16 half[6];
        u32 attributes = 0x200 | (mask & 1 ? 0 : 1u << 10), packed;

        for (packed = 0; packed < 2; packed++) {
            attributes = 0x600;
            for (k = 0; k < 4; k++) {
                attributes |= (mask >> k & 1) << (packed ? packed_bits : bits)[k];
            }
            begin();
            for (i = 0; i < 6; i++) {
                half[i] = (u16) offsets[i];
                if (i == 0 || i == 4) {
                    w8(packed ? 0x99 : 0x98);
                    w16((u16) offsets[i]);
                    continue;
                }
                wdata(offsets[i], packed ? 12 : 24);
                if (mask & 1) {
                    wdata(offsets[i] + 0x30, 4);
                }
                for (k = 0; k < 3; k++) {
                    if (mask & (2 << k)) {
                        wdata(offsets[i] + (packed ? 0xC + 4 * k : 0x18 + 8 * k), packed ? 4 : 8);
                    }
                }
            }
            if (packed) {
                fn_80078944(attributes, vertices, half, 6);
            } else {
                fn_80078884(attributes, vertices, (void*) offsets, 6);
            }
            end(packed ? "packed strips" : "float strips");
        }
    }
}

static void test_registers(void)
{
    f32 m[12];
    u32 i, k, id;

    for (i = 0; i < 12; i++) {
        m[i] = 1.5f * (f32) i - 4.0f;
    }
    memcpy(__LCMemory, m, sizeof(m));
    for (k = 0; k < 2; k++) {
        id = k == 0 ? 7 : 0;
        begin();
        w8(0x10);
        w32(0xB0000 | id * 12);
        for (i = 0; i < 12; i++) {
            u32 v;
            memcpy(&v, &m[i], 4);
            w32(v);
        }
        w8(0x10);
        w32(0x80400 + id * 9);
        for (i = 0; i < 12; i++) {
            u32 v;
            memcpy(&v, &m[i], 4);
            if (i % 4 != 3) {
                w32(v);
            }
        }
        if (k == 0) {
            u_gxutil_upload_some_mtx(m, 7);
        } else {
            fn_80072558();
        }
        end("matrix");
    }
    begin();
    w8(0x61);
    w32(0x00ABCDEF);
    w8(0x40);
    w32(OSCachedToPhysical(arena));
    w32(0x60);
    func_8008D6BC(0x00ABCDEF);
    fn_80078344(arena, 0x60);
    end("BP register and list call");
}

// Lists of every length around their size, with stores of 1 to 48 bytes.
static void test_recording(void)
{
    static u8 bytes[600];
    u32 size, len, i;

    for (i = 0; i < sizeof(bytes); i++) {
        bytes[i] = (u8) (i * 7 + 1);
    }
    for (size = 32; size <= 512; size += 32) {
        for (len = 0; len < size + 40; len++) {
            u32 at = 0, step = 1 + len % 48, got, fits = ((len + 32) & ~31u) <= size;

            memset(list, 0xEE, 1024);
            GXBeginDisplayList(list, size);
            while (at < len) {
                u32 n = step < len - at ? step : len - at;

                __GXPipeCopy(bytes + at, n);
                at += n;
            }
            got = GXEndDisplayList();
            CHECK(got == (fits ? (len + 32) & ~31u : 0));
            CHECK(!fits || memcmp(list, bytes, len) == 0);
            for (i = size; i < size + 256; i++) {
                if (list[i] != 0xEE) {
                    break;
                }
            }
            CHECK(i == size + 256);
            if (failures > 10) {
                return;
            }
        }
    }
}

static u32 draws, vertices;

static void on_draw(GpState* s, int prim, int vat, u32 count, const u8* data)
{
    draws++;
    vertices += count;
}

static void nothing(GpState* s) {}

// A recorded list, called twice between draws made at once: the GP gets all of them, and the GX state is as before.
static void test_call(void)
{
    u32 size, before = gx->genMode;
    GXBool a, b, idle = 0, c, d;
    int i, k;

    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXBegin(GX_TRIANGLES, GX_VTXFMT0, 3);
    for (i = 0; i < 3; i++) {
        GXPosition3f32((f32) i, (f32) (i & 1), 2);
    }
    gp_fifo_sync();
    CHECK(draws == 1 && vertices == 3);
    GXBeginDisplayList(list, 4096);
    GXBegin(GX_QUADS, GX_VTXFMT0, 200);
    for (i = 0; i < 200; i++) {
        GXPosition3f32((f32) i, 1, 2);
    }
    GXSetCullMode(GX_CULL_ALL);
    size = GXEndDisplayList();
    CHECK(size != 0 && gx->genMode == before);
    gp_fifo_sync();
    CHECK(draws == 1);
    for (k = 0; k < 2; k++) {
        GXCallDisplayList(list, size);
        GXBegin(GX_TRIANGLES, GX_VTXFMT0, 3);
        for (i = 0; i < 3; i++) {
            GXPosition3f32((f32) i, (f32) (i & 1), 2);
        }
    }
    for (i = 0; i < 5000 && !idle; i++) {
        GXGetGPStatus(&a, &b, &idle, &c, &d);
        usleep(1000);
    }
    CHECK(idle && draws == 5 && vertices == 3 + 2 * 203);
}

int main(void)
{
    static const GpBackend backend = { on_draw, nothing, nothing, nothing, nothing };
    GpStats st;

    ps3_intr_init();
    arena = memalign(32, ARENA_SIZE);
    if (arena == NULL || !ps3_mem_add_region(arena, ARENA_SIZE)) {
        return 2;
    }
    list = arena + 0x10000;
    gp_init(&backend, 0x10000);
    GXInit(arena + 0x20000, 0x40000);
    test_strips();
    test_registers();
    test_recording();
    test_call();
    gp_get_stats(&st);
    CHECK(st.unknown_opcodes == 0 && st.bad_addresses == 0);
    finish();
}
