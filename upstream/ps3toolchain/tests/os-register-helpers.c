/* ppu-gcc -Os keeps registers in functions of the linker. Unpatched, "count" crashes the compiler, and with only that
   fixed "sum" never returns. Prints PASS; the exit code is 0. */
extern int printf(const char *, ...);
struct N { struct N *n; void (*f)(struct N *, int); int v; };
#define NI __attribute__((noinline, noclone))
NI void set(struct N *n, int v) { n->v = v; }
NI void count(struct N *n, int v) { for (; n; n = n->n) n->f(n, v++); }
NI double inc(double x) { return x + 1; }
NI double sum(double a, double b, double c) { double d = inc(a), e = inc(b), f = inc(c); return d * e + f + a + b + c; }
NI float mix(float a, int i, int j) { int k = (int) inc(i), l = (int) inc(j); return (float) (inc(a) * k + l + i * j); }
int main(void)
{
    struct N c = { 0, set, 0 }, b = { &c, set, 0 }, a = { &b, set, 0 };
    int bad;
    count(&a, 5);
    bad = a.v != 5 || b.v != 6 || c.v != 7;
    bad |= sum(1, 2, 3) != 16.0;
    bad |= mix(1.5f, 2, 3) != 17.5f;
    printf(bad ? "FAIL\n" : "PASS\n");
    return bad;
}
