// gx/ranges.h: 400,000 takes and gives in a random order, against a map of the memory.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../gx/ranges.h"

#define SIZE (200u << 20)
#define HELD 6000

static Ranges m;
static uint8_t map[SIZE / RANGES_UNIT]; // 1: taken
static struct {
    uint32_t at, size;
} held[HELD];
static int errors;

static uint32_t rnd(void)
{
    static uint32_t x = 2463534242u;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static void check(bool ok, const char* what)
{
    if (!ok && errors++ < 10) {
        printf("wrong: %s\n", what);
    }
}

// The blocks follow each other without a gap, no two free ones touch, and each free one is in the list of its size.
static void check_all(void)
{
    uint32_t at = 0, listed = 0, frees = 0, n = 0, l;
    int i, before = -1;

    for (i = 0; i < RANGES_MAX && !(m.r[i].at == 0 && m.r[i].before == -1 && m.r[i].size != 0); i++) {
    }
    for (; i >= 0; before = i, i = m.r[i].after) {
        check(m.r[i].at == at && m.r[i].before == before, "the order");
        check(before < 0 || !(m.r[i].free && m.r[before].free), "two free blocks side by side");
        check(map[at / RANGES_UNIT] == !m.r[i].free, "taken or free");
        frees += m.r[i].free;
        at += m.r[i].size;
        n++;
    }
    check(at == SIZE, "the end");
    check(n == m.count, "the count");
    for (l = 0; l < RANGES_LISTS; l++) {
        for (i = m.list[l]; i >= 0; i = m.r[i].next) {
            check(m.r[i].free && ranges_list(m.r[i].size) == l, "a list");
            listed++;
        }
    }
    check(listed == frees, "the lists");
}

int main(void)
{
    uint32_t i, full = 0, most = 0;

    ranges_init(&m, SIZE);
    for (i = 0; i < 400000; i++) {
        uint32_t k = rnd() % HELD;

        if (held[k].size != 0) {
            const uint32_t units = (held[k].size + RANGES_UNIT - 1) / RANGES_UNIT;

            check(ranges_give(&m, held[k].at), "a block was not known");
            memset(&map[held[k].at / RANGES_UNIT], 0, units);
            held[k].size = 0;
        } else {
            const uint32_t size = rnd() % 200 == 0 ? rnd() % (9u << 20) + 1 : rnd() % (1u << (7 + rnd() % 11)) + 1;
            const uint32_t align = rnd() % 50 == 0 ? 0x10000 : 64u << rnd() % 3;
            const uint32_t units = (size + RANGES_UNIT - 1) / RANGES_UNIT, at = i % 3 == 0 ? ranges_take_top(&m, size, align) : ranges_take(&m, size, align);

            if (at == RANGES_NONE) {
                full++;
                continue;
            }
            check(at % align == 0 && at % RANGES_UNIT == 0, "the alignment");
            check(at + size <= SIZE, "past the end");
            check(memchr(&map[at / RANGES_UNIT], 1, units) == NULL, "two blocks at one place");
            memset(&map[at / RANGES_UNIT], 1, units);
            held[k].at = at;
            held[k].size = size;
        }
        most = m.used > most ? m.used : most;
        if (i % 4000 == 0) {
            check_all();
        }
    }
    check(!ranges_give(&m, 64), "gave what was not taken");
    for (i = 0; i < HELD; i++) {
        if (held[i].size != 0) {
            check(ranges_give(&m, held[i].at), "a block was not known at the end");
        }
    }
    memset(map, 0, sizeof(map));
    check_all();
    check(m.count == 1 && m.used == 0, "not one free block at the end");
    check(ranges_largest(&m) == SIZE, "the largest block");
    check(ranges_take_top(&m, 100, 0x10000) == SIZE - 0x10000 && ranges_largest(&m) == SIZE - 0x10000, "the top");
    check(ranges_give(&m, SIZE - 0x10000) && m.count == 1, "the top again");
    check(ranges_take(&m, SIZE, 0x10000) == 0, "the whole memory");
    check(ranges_take(&m, 1, 64) == RANGES_NONE, "more than there is");
    printf("%s: 400000 steps, at most %u MB taken, %u times no place; %d errors\n", errors == 0 ? "PASS" : "FAIL", most >> 20,
           full, errors);
    return errors != 0;
}
