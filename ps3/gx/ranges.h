// Blocks of a memory that the PPE should not read: all that is known about them is here, in main memory. For the RSX's
// memory (rsxdev_cell.c). librsx keeps its heap's lists in the RSX's memory itself, where one read takes about as long as
// hundreds of instructions: after 15 minutes of races, a texture's place took 40 to 80 ms to find.
// The free blocks are in lists by size, four for each power of two. A freed block joins its free neighbours.
#ifndef PS3_GX_RANGES_H
#define PS3_GX_RANGES_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define RANGES_UNIT 128u // of every offset and size
#define RANGES_MAX 12288 // blocks, free or not
#define RANGES_LISTS 128
#define RANGES_HASH 4096
#define RANGES_NONE 0xFFFFFFFFu

typedef struct Range {
    uint32_t at, size;
    int16_t before, after; // the neighbours in the memory; -1: none
    int16_t next, prev;    // free: of its list. Taken: next has the same hash. Unused: the next unused one
    bool free;
} Range;

typedef struct Ranges {
    Range r[RANGES_MAX];
    int16_t list[RANGES_LISTS], hash[RANGES_HASH], unused;
    uint32_t used, count;
} Ranges;

static inline uint32_t ranges_list(uint32_t size)
{
    uint32_t top = 31 - (uint32_t) __builtin_clz(size); // at least 7

    return top << 2 | (size >> (top - 2) & 3);
}

static inline uint32_t ranges_hash(uint32_t at)
{
    return (at / RANGES_UNIT * 2654435761u) >> 20;
}

static inline int ranges_new(Ranges* m)
{
    int i = m->unused;

    if (i >= 0) {
        m->unused = m->r[i].next;
        m->count++;
    }
    return i;
}

static inline void ranges_drop(Ranges* m, int i)
{
    m->r[i].next = m->unused;
    m->unused = (int16_t) i;
    m->count--;
}

static inline void ranges_link(Ranges* m, int i)
{
    int16_t* first = &m->list[ranges_list(m->r[i].size)];

    m->r[i].free = true;
    m->r[i].prev = -1;
    m->r[i].next = *first;
    if (*first >= 0) {
        m->r[*first].prev = (int16_t) i;
    }
    *first = (int16_t) i;
}

static inline void ranges_unlink(Ranges* m, int i)
{
    const Range* b = &m->r[i];

    if (b->prev >= 0) {
        m->r[b->prev].next = b->next;
    } else {
        m->list[ranges_list(b->size)] = b->next;
    }
    if (b->next >= 0) {
        m->r[b->next].prev = b->prev;
    }
    m->r[i].free = false;
}

// Offsets from 0 to size, a multiple of RANGES_UNIT.
static inline void ranges_init(Ranges* m, uint32_t size)
{
    int i;

    memset(m, 0, sizeof(*m));
    memset(m->list, 0xFF, sizeof(m->list));
    memset(m->hash, 0xFF, sizeof(m->hash));
    for (i = 0; i < RANGES_MAX; i++) {
        m->r[i].next = (int16_t) (i + 1 < RANGES_MAX ? i + 1 : -1);
    }
    i = ranges_new(m);
    m->r[i].at = 0;
    m->r[i].size = size;
    m->r[i].before = m->r[i].after = -1;
    ranges_link(m, i);
}

// Cuts block i after its first size bytes. The rest is a new block, in no list. A new one must be there.
static inline int ranges_cut(Ranges* m, int i, uint32_t size)
{
    int rest = ranges_new(m);
    Range *b = &m->r[i], *n = &m->r[rest];

    n->at = b->at + size;
    n->size = b->size - size;
    n->before = (int16_t) i;
    n->after = b->after;
    n->free = false;
    if (b->after >= 0) {
        m->r[b->after].before = (int16_t) rest;
    }
    b->after = (int16_t) rest;
    b->size = size;
    return rest;
}

// The offset of size bytes at a multiple of align, a power of two. RANGES_NONE when no free block has them.
static inline uint32_t ranges_take(Ranges* m, uint32_t size, uint32_t align)
{
    uint32_t l;

    if (size == 0 || size > 0x7FFFFFFFu || m->count + 2 > RANGES_MAX) {
        return RANGES_NONE;
    }
    size = (size + RANGES_UNIT - 1) & ~(RANGES_UNIT - 1);
    align = align < RANGES_UNIT ? RANGES_UNIT : align;
    for (l = ranges_list(size); l < RANGES_LISTS; l++) {
        int i;

        for (i = m->list[l]; i >= 0; i = m->r[i].next) {
            const uint32_t pad = -m->r[i].at & (align - 1);
            int16_t* bucket;

            if (m->r[i].size < size || m->r[i].size - size < pad) {
                continue;
            }
            ranges_unlink(m, i);
            if (pad != 0) {
                const int front = i;

                i = ranges_cut(m, front, pad);
                ranges_link(m, front);
            }
            if (m->r[i].size > size) {
                ranges_link(m, ranges_cut(m, i, size));
            }
            bucket = &m->hash[ranges_hash(m->r[i].at)];
            m->r[i].next = *bucket;
            *bucket = (int16_t) i;
            m->used += size;
            return m->r[i].at;
        }
    }
    return RANGES_NONE;
}

// As ranges_take, but from the end of the last free block that has them. What stays for long goes here, so that it does not lie
// between the blocks of ranges_take, whose places can then join again.
static inline uint32_t ranges_take_top(Ranges* m, uint32_t size, uint32_t align)
{
    uint32_t l, at = 0;
    int i, best = -1;
    int16_t* bucket;

    if (size == 0 || size > 0x7FFFFFFFu || m->count + 2 > RANGES_MAX) {
        return RANGES_NONE;
    }
    size = (size + RANGES_UNIT - 1) & ~(RANGES_UNIT - 1);
    align = align < RANGES_UNIT ? RANGES_UNIT : align;
    for (l = ranges_list(size); l < RANGES_LISTS; l++) {
        for (i = m->list[l]; i >= 0; i = m->r[i].next) {
            const Range* b = &m->r[i];

            if (b->size >= size && ((b->at + b->size - size) & ~(align - 1)) >= b->at && (best < 0 || b->at > m->r[best].at)) {
                best = i;
                at = (b->at + b->size - size) & ~(align - 1);
            }
        }
    }
    if (best < 0) {
        return RANGES_NONE;
    }
    i = best;
    ranges_unlink(m, i);
    if (at != m->r[i].at) {
        const int front = i;

        i = ranges_cut(m, front, at - m->r[front].at);
        ranges_link(m, front);
    }
    if (m->r[i].size > size) {
        ranges_link(m, ranges_cut(m, i, size));
    }
    bucket = &m->hash[ranges_hash(at)];
    m->r[i].next = *bucket;
    *bucket = (int16_t) i;
    m->used += size;
    return at;
}

// The size of the largest free block.
static inline uint32_t ranges_largest(const Ranges* m)
{
    uint32_t most = 0;
    int l, i;

    for (l = RANGES_LISTS - 1; l >= 0 && most == 0; l--) {
        for (i = m->list[l]; i >= 0; i = m->r[i].next) {
            most = m->r[i].size > most ? m->r[i].size : most;
        }
    }
    return most;
}

// Joins block i with the one after it; neither is in a list.
static inline void ranges_join(Ranges* m, int i)
{
    const int gone = m->r[i].after;

    m->r[i].size += m->r[gone].size;
    m->r[i].after = m->r[gone].after;
    if (m->r[i].after >= 0) {
        m->r[m->r[i].after].before = (int16_t) i;
    }
    ranges_drop(m, gone);
}

// False when no block taken is at this offset.
static inline bool ranges_give(Ranges* m, uint32_t at)
{
    int16_t* p = &m->hash[ranges_hash(at)];
    int i;

    while (*p >= 0 && m->r[*p].at != at) {
        p = &m->r[*p].next;
    }
    if (*p < 0) {
        return false;
    }
    i = *p;
    *p = m->r[i].next;
    m->used -= m->r[i].size;
    if (m->r[i].after >= 0 && m->r[m->r[i].after].free) {
        ranges_unlink(m, m->r[i].after);
        ranges_join(m, i);
    }
    if (m->r[i].before >= 0 && m->r[m->r[i].before].free) {
        i = m->r[i].before;
        ranges_unlink(m, i);
        ranges_join(m, i);
    }
    ranges_link(m, i);
    return true;
}

#endif
