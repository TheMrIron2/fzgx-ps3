/* -mptr32 -mlong32: a 4-byte long with the 64-bit calling convention. Prints PASS; the exit code is 0. */
extern int printf(const char *, ...);
#define NI __attribute__((noinline, noclone))
struct S { char c; long n; long long w; unsigned long u; void *p; };
_Static_assert(sizeof(long) == 4 && sizeof(1L) == 4 && sizeof(long long) == 8 && sizeof(void *) == 4, "sizes");
_Static_assert(sizeof(struct S) == 24 && __builtin_offsetof(struct S, w) == 8, "layout");
_Static_assert(sizeof(__SIZE_TYPE__) == 4 && sizeof(__INT64_TYPE__) == 8 && sizeof(__INTMAX_TYPE__) == 8, "types");
NI unsigned long sub(unsigned long a, unsigned long b) { return a - b; }
NI long shr(long a, int n) { return a >> n; }
NI long mul(long a, long b) { return (long) ((unsigned long) a * (unsigned long) b); }
NI long long wide(long a) { return a; }
NI unsigned long long uwide(unsigned long a) { return a; }
NI long sum(int n, ...) { __builtin_va_list v; long s = 0; __builtin_va_start(v, n); while (n--) s += __builtin_va_arg(v, long); __builtin_va_end(v); return s; }
NI double fl(unsigned long a) { return (double) a; }
int main(void)
{
    int bad = 0;
    bad |= sub(1, 2) != 0xFFFFFFFFul || !(sub(1, 2) > 0x7FFFFFFFul);
    bad |= shr((long) 0x80000000ul, 31) != -1;
    bad |= mul(0x10001, 0x10001) != 0x20001;
    bad |= wide(-5) != -5ll || uwide((unsigned long) -5) != 0xFFFFFFFBull;
    bad |= sum(3, -1L, 0x7FFFFFFFL, 1L) != 0x7FFFFFFFL;
    bad |= fl(0xFFFFFFFFul) != 4294967295.0;
    printf(bad ? "FAIL\n" : "PASS\n");
    return bad;
}
