// See resident.h.
#include "resident.h"

#include <malloc.h>
#include <string.h>

#include "../os/copy.h"
#include "../os/sync.h"

#define RANGES 256
// Files this near to each other are one range: a read of what is between them takes less than another search on the disk.
#define GAP 0x8000

static struct Range {
    uint32_t at, size;
    uint32_t have; // read so far
    uint8_t* data;
} ranges[RANGES];
static uint32_t count, current, wanted, held;

// Read ahead. All of it with the mutex, but for the bytes that the reader brings to the one that is busy, which stays where it is.
static PsMutex mutex = PS_MUTEX_INIT;
static struct Range ahead[AHEAD_FILES];
static uint32_t ahead_used[AHEAD_FILES], ahead_uses;
static struct Range* busy;

void ps3_resident_reset(void)
{
    uint32_t i;

    for (i = 0; i < count; i++) {
        free(ranges[i].data);
    }
    memset(ranges, 0, sizeof(ranges));
    ps_mutex_lock(&mutex);
    for (i = 0; i < AHEAD_FILES; i++) {
        free(ahead[i].data);
    }
    memset(ahead, 0, sizeof(ahead));
    busy = NULL;
    ps_mutex_unlock(&mutex);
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

void ps3_resident_ahead(uint32_t at, uint32_t size)
{
    uint32_t i, oldest = AHEAD_FILES;

    size = (size + 31) & ~31u;
    if (size == 0 || size > AHEAD_BYTES) {
        return;
    }
    ps_mutex_lock(&mutex);
    for (i = 0; i < AHEAD_FILES; i++) {
        if (ahead[i].size == size && ahead[i].at == at) {
            oldest = i;
            break;
        }
        if (&ahead[i] != busy && (oldest == AHEAD_FILES || ahead_used[i] < ahead_used[oldest])) {
            oldest = i;
        }
    }
    if (i == AHEAD_FILES) {
        struct Range* r = &ahead[oldest];

        free(r->data);
        r->at = at;
        r->have = 0;
        r->data = memalign(128, size);
        r->size = r->data != NULL ? size : 0;
    }
    ahead_used[oldest] = ++ahead_uses;
    ps_mutex_unlock(&mutex);
}

static bool piece(struct Range* r, uint32_t* at, void** dst, uint32_t* size)
{
    *at = r->at + r->have;
    *dst = r->data + r->have;
    *size = r->size - r->have < RESIDENT_PIECE ? r->size - r->have : RESIDENT_PIECE;
    return true;
}

bool ps3_resident_next(uint32_t* at, void** dst, uint32_t* size)
{
    struct Range* r;
    uint32_t i;

    ps_mutex_lock(&mutex);
    for (i = 0; i < AHEAD_FILES; i++) {
        if (ahead[i].have < ahead[i].size) {
            busy = &ahead[i];
            piece(busy, at, dst, size);
            ps_mutex_unlock(&mutex);
            return true;
        }
    }
    ps_mutex_unlock(&mutex);
    for (; current < count; current++) {
        r = &ranges[current];
        if (r->have < r->size && (r->data != NULL || (r->data = memalign(128, r->size)) != NULL)) {
            return piece(r, at, dst, size);
        }
    }
    return false;
}

void ps3_resident_got(bool ok)
{
    struct Range* r = &ranges[current];
    uint32_t size;

    ps_mutex_lock(&mutex);
    if (busy != NULL) {
        r = busy;
        size = r->size - r->have < RESIDENT_PIECE ? r->size - r->have : RESIDENT_PIECE;
        r->have += size;
        if (!ok) {
            r->size = r->have = 0;
        }
        busy = NULL;
        ps_mutex_unlock(&mutex);
        return;
    }
    ps_mutex_unlock(&mutex);
    size = r->size - r->have < RESIDENT_PIECE ? r->size - r->have : RESIDENT_PIECE;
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
    uint32_t i;

    if (from != NULL) {
        ps3_copy(dst, from, size);
        return true;
    }
    ps_mutex_lock(&mutex);
    for (i = 0; i < AHEAD_FILES && from == NULL; i++) {
        const struct Range* r = &ahead[i];

        if (at >= r->at && at - r->at < r->have && size <= r->have - (at - r->at)) {
            from = r->data + (at - r->at);
            ps3_copy(dst, from, size);
        }
    }
    ps_mutex_unlock(&mutex);
    return from != NULL;
}

uint32_t ps3_resident_held(void)
{
    return held;
}
