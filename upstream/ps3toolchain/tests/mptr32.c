// Exercises 4-byte pointers: layout, arithmetic, function pointers, varargs, statics. Exit code 0 when all is well.
typedef unsigned int u32; typedef unsigned long long u64; typedef __builtin_va_list va_list;
extern int printf(const char*, ...); extern void* memset(void*, int, __SIZE_TYPE__); extern int strcmp(const char*, const char*);
#define NI __attribute__((noinline, noclone))
static int bad;
#define CHECK(x) do { if (!(x)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
struct Node { struct Node* next; void (*fn)(struct Node*, int); const char* name; int v; };
static void hit(struct Node* n, int v) { n->v = v; }
static struct Node b = { 0, hit, "b", 2 }, a = { &b, hit, "a", 1 };
static int arr[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
static int* const mid = &arr[4];
static void (*table[2])(struct Node*, int) = { hit, 0 };
struct Tex { u32 r[4]; void* user; u32 fmt, tlut; unsigned short n; unsigned char f, g; };
_Static_assert(sizeof(void*) == 4 && sizeof(struct Node) == 16 && sizeof(struct Tex) == 32 && sizeof(__SIZE_TYPE__) == 4, "size");
NI int at(int* p, int i) { return p[i]; }
NI int atu(int* p, u32 i) { return p[i - 1u]; }
NI int loop(int* p, int n) { int s = 0; int* e = p + n; for (; p != e; p++) s = s * 3 + *p; return s; }
NI int back(int* e, int n) { int s = 0; while (n--) s = s * 3 + *--e; return s; }
NI void call(struct Node* n, int v) { for (; n; n = n->next) n->fn(n, v++); }
NI u32 cast(void* p) { return (u32) p; }
NI void* uncast(u32 p) { return (void*) p; }
NI u64 wide(void* p) { return (u64) (u32) p; }
NI void** slot(void** pp, void* v) { *pp++ = v; return pp; }
NI long diff(int* x, int* y) { return x - y; }
NI int high(u64 junk, char* p) { return p[(int) junk]; }
NI int va(int n, ...) { va_list ap; int s = 0; __builtin_va_start(ap, n); while (n--) { int* p = __builtin_va_arg(ap, int*); s += *p + (int) __builtin_va_arg(ap, double); } __builtin_va_end(ap); return s; }
NI struct Node bystruct(struct Node n) { n.v++; n.next = &a; return n; }
NI int many(int c1, int c2, int c3, int c4, int c5, int c6, int c7, int c8, int* p9, int* p10) { return *p9 * 100 + *p10; }
NI int sw(int x) { switch (x) { case 0: return 5; case 1: return 9; case 2: return 1; case 3: return 77; case 4: return 8; case 5: return 12; case 6: return 3; } return -1; }
NI int go(int x) { static void* t[] = { &&l0, &&l1 }; goto *t[x]; l0: return 10; l1: return 11; }
NI void* alloc(int n) { char* p = __builtin_alloca(n); memset(p, 7, n); return (void*) (u32) p[n - 1]; }
/* Constants in the TOC keep their place in an 8-byte entry, constructors are called, thread-local variables have addresses. */
NI u64 big(int x) { return x ? 0x123456789ABCDEF1ull : 0xFEDCBA9876543211ull; }
static int built; __attribute__((constructor)) static void build(void) { built += 5; }
static __thread struct Node tn = { &a, hit, "tls", 3 };
NI struct Node* tls(void) { return &tn; }
int main(void)
{
    volatile int neg = -2; struct Node c; void* pp[2]; int x = 3, y = 4;
    CHECK(at(mid, neg) == 2); CHECK(at(mid, 3) == 7); CHECK(atu(arr, 1) == 0); CHECK(atu(&arr[7], 0) == 6);
    CHECK(loop(arr, 8) == back(arr, 0) + loop(arr, 8)); CHECK(loop(arr, 3) == 5); CHECK(back(arr + 3, 3) == 21);
    call(&a, 50); CHECK(a.v == 50 && b.v == 51); table[0](&b, 9); CHECK(b.v == 9 && table[1] == 0);
    CHECK(!strcmp(a.next->name, "b")); CHECK(uncast(cast(&a)) == (void*) &a); CHECK(wide(&a) == cast(&a));
    CHECK(slot(pp, &x) == pp + 1 && pp[0] == &x); CHECK(diff(&arr[1], &arr[5]) == -4);
    CHECK(high(0xFFFFFFFFFFFFFFFFull, (char*) "xyz" + 1) == 'x');
    CHECK(va(2, &x, 10.0, &y, 20.0) == 37); c = bystruct(b); CHECK(c.v == 10 && c.next == &a && c.fn == hit);
    CHECK(many(1, 2, 3, 4, 5, 6, 7, 8, &x, &y) == 304); CHECK(sw(3) == 77 && sw(9) == -1 && go(1) == 11 && go(0) == 10);
    CHECK((u32) alloc(100) == 7); CHECK(big(1) == 0x123456789ABCDEF1ull && big(0) == 0xFEDCBA9876543211ull); CHECK(built == 5);
    CHECK(tls()->next == &a && !strcmp(tls()->name, "tls")); tls()->fn(tls(), 8); CHECK(tn.v == 8);
    CHECK((u32) uncast(0x80000000u) > 0x7FFFFFFFu && wide(uncast(0xC0000000u)) == 0xC0000000ull);
    printf(bad ? "FAILED %d\n" : "PASS\n", bad); return bad != 0;
}
