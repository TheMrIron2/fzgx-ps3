// See resident.h.
#include "resident.h"

#include <malloc.h>
#include <string.h>

#define RANGES 256
// Files this near to each other are one range: a read of what is between them takes less than another search on the disk.
#define GAP 0x8000

static struct Range {
    uint32_t at, size;
    uint32_t have; // read so far
    uint8_t* data;
} ranges[RANGES];
static uint32_t count, current, wanted, held;

void ps3_resident_reset(void)
{
    uint32_t i;

    for (i = 0; i < count; i++) {
        free(ranges[i].data);
    }
    memset(ranges, 0, sizeof(ranges));
    count = current = wanted = held = 0;
}

void ps3_resident_want(uint32_t at, uint32_t size)
{
    // Reads are of whole 32 bytes.
    const uint32_t end = (at + size + 31) & ~31u;
    struct Range* r = count != 0 ? &ranges[count - 1] : NULL;

    if (size == 0) {
        return;
    }
    if (r != NULL && at >= r->at && at <= r->at + r->size + GAP) {
        const uint32_t more = end > r->at + r->size ? end - (r->at + r->size) : 0;

        if (wanted + more <= RESIDENT_BYTES) {
            r->size += more;
            wanted += more;
        }
        return;
    }
    if (count == RANGES || wanted + (end - at) > RESIDENT_BYTES) {
        return;
    }
    ranges[count].at = at;
    ranges[count].size = end - at;
    wanted += end - at;
    count++;
}

bool ps3_resident_next(uint32_t* at, void** dst, uint32_t* size)
{
    struct Range* r;

    for (; current < count; current++) {
        r = &ranges[current];
        if (r->have < r->size && (r->data != NULL || (r->data = memalign(128, r->size)) != NULL)) {
            *at = r->at + r->have;
            *dst = r->data + r->have;
            *size = r->size - r->have < RESIDENT_PIECE ? r->size - r->have : RESIDENT_PIECE;
            return true;
        }
    }
    return false;
}

void ps3_resident_got(bool ok)
{
    struct Range* r = &ranges[current];
    const uint32_t size = r->size - r->have < RESIDENT_PIECE ? r->size - r->have : RESIDENT_PIECE;

    if (!ok) {
        current++;
        return;
    }
    held += size;
    // The bytes before their number.
    __atomic_store_n(&r->have, r->have + size, __ATOMIC_RELEASE);
}

const uint8_t* ps3_resident_at(uint32_t at, uint32_t size)
{
    uint32_t i;

    for (i = 0; i < count; i++) {
        const struct Range* r = &ranges[i];
        const uint32_t from = at - r->at, have = __atomic_load_n(&r->have, __ATOMIC_ACQUIRE);

        if (at >= r->at && from < have && size <= have - from) {
            return r->data + from;
        }
    }
    return NULL;
}

bool ps3_resident_read(uint32_t at, void* dst, uint32_t size)
{
    const uint8_t* from = ps3_resident_at(at, size);

    if (from != NULL) {
        memcpy(dst, from, size);
    }
    return from != NULL;
}

uint32_t ps3_resident_held(void)
{
    return held;
}
