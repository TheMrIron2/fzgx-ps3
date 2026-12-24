// A pool of blocks inside one piece of memory: first fit, and a freed block joins its free neighbours. For the textures
// in main memory (rsxdev_cell.c, and rsxdev_soft.c on the PC). Offsets, not pointers, so both pointer sizes can use it.
#ifndef PS3_GX_POOL_H
#define PS3_GX_POOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define POOL_ALIGN 128u // of a block's data; each has a header of this size before it
#define POOL_NONE 0xFFFFFFFFu

typedef struct PoolBlock {
    uint32_t size;       // with the header
    uint32_t before;     // the block in front of this one
    uint32_t next, prev; // of the free blocks
    uint32_t free;
} PoolBlock;

typedef struct Pool {
    uint8_t* mem;
    uint32_t size, first_free, used;
} Pool;

static inline PoolBlock* pool_at(const Pool* p, uint32_t at)
{
    return (PoolBlock*) (void*) (p->mem + at);
}

static inline void pool_link(Pool* p, uint32_t at)
{
    PoolBlock* b = pool_at(p, at);

    b->free = 1;
    b->prev = POOL_NONE;
    b->next = p->first_free;
    if (b->next != POOL_NONE) {
        pool_at(p, b->next)->prev = at;
    }
    p->first_free = at;
}

static inline void pool_unlink(Pool* p, uint32_t at)
{
    PoolBlock* b = pool_at(p, at);

    b->free = 0;
    if (b->prev != POOL_NONE) {
        pool_at(p, b->prev)->next = b->next;
    } else {
        p->first_free = b->next;
    }
    if (b->next != POOL_NONE) {
        pool_at(p, b->next)->prev = b->prev;
    }
}

// mem and size: multiples of POOL_ALIGN.
static inline void pool_init(Pool* p, void* mem, uint32_t size)
{
    p->mem = mem;
    p->size = size;
    p->used = 0;
    p->first_free = POOL_NONE;
    pool_at(p, 0)->size = size;
    pool_at(p, 0)->before = POOL_NONE;
    pool_link(p, 0);
}

static inline void pool_set_before(Pool* p, uint32_t at, uint32_t before)
{
    if (at < p->size) {
        pool_at(p, at)->before = before;
    }
}

// The offset of size bytes, POOL_NONE when no free block is that large.
static inline uint32_t pool_take(Pool* p, uint32_t size)
{
    uint32_t want, at;

    if (size > p->size) {
        return POOL_NONE;
    }
    want = ((size + POOL_ALIGN - 1) & ~(POOL_ALIGN - 1)) + POOL_ALIGN;
    for (at = p->first_free; at != POOL_NONE; at = pool_at(p, at)->next) {
        PoolBlock* b = pool_at(p, at);

        if (b->size < want) {
            continue;
        }
        pool_unlink(p, at);
        if (b->size - want >= 2 * POOL_ALIGN) {
            uint32_t rest = at + want;

            pool_at(p, rest)->size = b->size - want;
            pool_at(p, rest)->before = at;
            pool_set_before(p, at + b->size, rest);
            b->size = want;
            pool_link(p, rest);
        }
        p->used += b->size;
        return at + POOL_ALIGN;
    }
    return POOL_NONE;
}

static inline void pool_give(Pool* p, uint32_t offset)
{
    uint32_t at = offset - POOL_ALIGN, after;
    PoolBlock* b = pool_at(p, at);

    p->used -= b->size;
    after = at + b->size;
    if (after < p->size && pool_at(p, after)->free) {
        pool_unlink(p, after);
        b->size += pool_at(p, after)->size;
    }
    if (b->before != POOL_NONE && pool_at(p, b->before)->free) {
        uint32_t size = b->size;

        at = b->before;
        b = pool_at(p, at);
        pool_unlink(p, at);
        b->size += size;
    }
    pool_set_before(p, at + b->size, at);
    pool_link(p, at);
}

#endif
