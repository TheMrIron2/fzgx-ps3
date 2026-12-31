// The cases that -m32 gets wrong on a CPU in 64-bit mode, and the plugin's own. With a main() that prints check()'s
// first failure: ppu-gcc -O2 -fplugin=ptr4.so -fplugin-arg-ptr4-long -c test.c, linked for ppc64 Linux and run in QEMU.
// Again without -fplugin-arg-ptr4-long, with -DLAYER -U__SIZE_TYPE__ '-D__SIZE_TYPE__=unsigned int'.
typedef unsigned u; typedef unsigned long long u64;
struct N { struct N *next; int v; char *name; int (*fn)(int); int **table; };
#define NI __attribute__((noinline))
__SIZE_TYPE__ strlen(const char*);
#ifdef LAYER
#define LONG 8
NI int zeros(unsigned long x){return __builtin_clzl(x);}
#else
#define LONG 4
#endif
_Static_assert(sizeof(long)==LONG&&sizeof(void*)==4&&sizeof(struct N)==20&&sizeof(sizeof(int))==4,"sizes");
#define BIG 0x123456789ull
u64 wide; NI u64 load(u64*p){return __atomic_load_n(p,__ATOMIC_SEQ_CST);} NI void store(u64*p,u64 v){__atomic_store_n(p,v,__ATOMIC_SEQ_CST);}
NI u64 add(u64*p,u64 v){return __atomic_fetch_add(p,v,__ATOMIC_SEQ_CST);} NI u64 swap(u64*p,u64 v){return __atomic_exchange_n(p,v,__ATOMIC_SEQ_CST);}
NI int cas(u64*p,u64 a,u64 b){return __atomic_compare_exchange_n(p,&a,b,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);}
NI u64 sync_add(u64*p,u64 v){return __sync_add_and_fetch(p,v);} NI u64 sync_cas(u64*p,u64 a,u64 b){return __sync_val_compare_and_swap(p,a,b);}
NI u64 turned(u64 x){return __builtin_bswap64(x);}
static int dbl(int x){return 2*x;} static int d[4]={10,20,30,40}; static int *rows[2]={d+1,d+2};
struct N n2={0,5,"abc",dbl,rows},n1={&n2,1,"xyz",dbl,rows}; int *g; int big[64];
NI int neg_index(int*p,int i){return p[i];} NI u64 add64(u64 a,u64 b){return a+b;} NI int iszero(u a,u b){u r=a+b;return r==0;}
NI int sum(struct N*n,int i){int s=0;for(;n;n=n->next)s+=n->v+n->name[i]+n->fn(i)+n->table[i][-1];return s;}
NI void addr(int i){g=big+i;} NI int before(char*a,char*b){return a<b;} NI long diff(int*a,int*b){return a-b;}
int check(int*bad){int n=0;
#define C(x) do{n++;if(!(x)){*bad=n;return n;}}while(0)
 big[7]=77; C(neg_index(big+8,-1)==77); C(add64(0xFFFFFFFFull,1)==0x100000000ull); C(iszero(0xFFFFFFFFu,1));
 C(sum(&n1,1)==1+'y'+2+20+5+'b'+2+20); addr(7); C(*g==77); C(before((char*)0x70000000,(char*)0x90000000)); C(diff(big+3,big+9)==-6);
 // Values above 4 GB: the 64-bit atomics keep all of them.
 store(&wide,BIG); C(wide==BIG); C(load(&wide)==BIG); C(add(&wide,BIG)==BIG); C(wide==2*BIG); C(swap(&wide,BIG)==2*BIG);
 C(!cas(&wide,0x23456789ull,1)); C(cas(&wide,BIG,3*BIG)); C(wide==3*BIG); C(sync_add(&wide,BIG)==4*BIG);
 C(sync_cas(&wide,4*BIG,BIG)==4*BIG); C(wide==BIG); C(turned(BIG)==0x8967452301000000ull);
#ifdef LAYER
 C(zeros(1ul<<40)==23);
#endif
 // GCC knows the C library's functions by their declarations, and works this one out itself.
 C(__builtin_constant_p(strlen("abcd")));
 *bad=0; return n; }
