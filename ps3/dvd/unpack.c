// The original copies each byte through a window of the last 4096. The unpacked data holds the same bytes, and this copies up
// to eight of them at once.
#include "unpack.h"

#include <string.h>

#define GROUP 17        // a flag byte and eight items of up to two bytes
#define GROUP_OUT 152   // what a group unpacks to at most, eight times 18 bytes, and the overrun of the last copy
#define WINDOW 4096
#define WINDOW_START (WINDOW - 18) // where the original's first byte goes

// The bytes before the start are 0, as the original's window begins.
static uint8_t* copy_slow(const Unpack* u, uint8_t* out, uint32_t back, uint32_t n)
{
    for (; n != 0 && out < u->end; n--, out++) {
        *out = (uint32_t) (out - u->start) >= back ? out[-(intptr_t) back] : 0;
    }
    return out;
}

static inline uint32_t distance(const Unpack* u, const uint8_t* out, uint32_t a, uint32_t b)
{
    uint32_t back = ((uint32_t) (out - u->start) + WINDOW_START - (a | (b & 0xF0) << 4)) & (WINDOW - 1);

    return back != 0 ? back : WINDOW;
}

const uint8_t* ps3_unpack(Unpack* u, const uint8_t* src, const uint8_t* end, bool last)
{
    uint8_t* out = u->out;
    uint32_t flags, back, n, i;
    int k;

    while (end - src >= GROUP && u->end - out >= GROUP_OUT) {
        flags = *src++;
        if (flags == 0xFF) {
            memcpy(out, src, 8);
            out += 8;
            src += 8;
            continue;
        }
        for (k = 0; k < 8; k++, flags >>= 1) {
            if (flags & 1) {
                *out++ = *src++;
                continue;
            }
            back = distance(u, out, src[0], src[1]);
            n = (src[1] & 0xF) + 3;
            src += 2;
            if ((uint32_t) (out - u->start) < back) {
                out = copy_slow(u, out, back, n);
            } else if (back >= 8) {
                const uint8_t* from = out - back;

                memcpy(out, from, 8);
                if (n > 8) {
                    memcpy(out + 8, from + 8, 8);
                    if (n > 16) {
                        memcpy(out + 16, from + 16, 8);
                    }
                }
                out += n;
            } else { // a run: reads only what was there before it, as the PPE waits long for a byte just written
                const uint8_t* from = out - back;

                for (i = 0; n != 0; n--) {
                    *out++ = from[i];
                    i = i + 1 == back ? 0 : i + 1;
                }
            }
        }
    }
    // The end of the data, with the original's checks.
    while (src < end && (last || end - src >= GROUP)) {
        flags = *src++;
        for (k = 0; k < 8 && src < end; k++, flags >>= 1) {
            if (flags & 1) {
                if (out < u->end) {
                    *out++ = *src;
                }
                src++;
            } else {
                if (end - src < 2) {
                    src = end;
                    break;
                }
                out = copy_slow(u, out, distance(u, out, src[0], src[1]), (src[1] & 0xF) + 3);
                src += 2;
            }
        }
    }
    u->out = out;
    return src;
}
