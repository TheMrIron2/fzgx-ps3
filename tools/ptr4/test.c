// The cases that -m32 gets wrong on a CPU in 64-bit mode, and the plugin's own. With a main() that prints check()'s
// first failure: ppu-gcc -O2 -fplugin=ptr4.so -fplugin-arg-ptr4-long -c test.c, linked for ppc64 Linux and run in QEMU.
typedef unsigned u; typedef unsigned long long u64;
struct N { struct N *next; int v; char *name; int (*fn)(int); int **table; };
#define NI __attribute__((noinline))
_Static_assert(sizeof(long)==4&&sizeof(void*)==4&&sizeof(struct N)==20&&sizeof(sizeof(int))==4,"sizes");
static int dbl(int x){return 2*x;} static int d[4]={10,20,30,40}; static int *rows[2]={d+1,d+2};
struct N n2={0,5,"abc",dbl,rows},n1={&n2,1,"xyz",dbl,rows}; int *g; int big[64];
NI int neg_index(int*p,int i){return p[i];} NI u64 add64(u64 a,u64 b){return a+b;} NI int iszero(u a,u b){u r=a+b;return r==0;}
NI int sum(struct N*n,int i){int s=0;for(;n;n=n->next)s+=n->v+n->name[i]+n->fn(i)+n->table[i][-1];return s;}
NI void addr(int i){g=big+i;} NI int before(char*a,char*b){return a<b;} NI long diff(int*a,int*b){return a-b;}
int check(int*bad){int n=0;
#define C(x) do{n++;if(!(x)){*bad=n;return n;}}while(0)
 big[7]=77; C(neg_index(big+8,-1)==77); C(add64(0xFFFFFFFFull,1)==0x100000000ull); C(iszero(0xFFFFFFFFu,1));
 C(sum(&n1,1)==1+'y'+2+20+5+'b'+2+20); addr(7); C(*g==77); C(before((char*)0x70000000,(char*)0x90000000)); C(diff(big+3,big+9)==-6);
 *bad=0; return n; }
