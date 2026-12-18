/* Functions whose liballocs types uq_core resolves: scalars, a padded
 * struct by value, and what resolve and cross_reject refuse. */

#include <stdarg.h>

int add(int a, int b) { return a + b; }

double scale(double x, int k) { return x * k; }

struct pt { int x; double y; };   /* 4 bytes of padding after x */
double norm1(struct pt p) { return (p.x < 0 ? -p.x : p.x) + (p.y < 0 ? -p.y : p.y); }

union u { int i; float f; };
int takes_union(union u v) { return v.i; }

struct bf { int a : 3; int b : 5; };
int takes_bf(struct bf v) { return v.a + v.b; }

struct f2 { float v[2]; };
float sum_f2(struct f2 s) { return s.v[0] + s.v[1]; }

struct tag { char c[8]; };
int tag0(struct tag t) { return t.c[0]; }

static char name_buf[] = "pt";
char *name(void) { return name_buf; }

int deref(int *p) { return *p; }

/* Only a pointer to plain char is a string, as in the JIT path. */
int slen(const char *s) { int n = 0; while (s[n]) ++n; return n; }
int ufirst(unsigned char *p) { return p[0]; }

int vsum(int n, ...)
{
    va_list ap;
    int sum = 0;
    va_start(ap, n);
    while (n-- > 0) sum += va_arg(ap, int);
    va_end(ap);
    return sum;
}

/* A stub as pystubgen --uniqtype writes one: a plain jump through its slot. */
__attribute__((visibility("hidden"))) void *stub_slot;
void **stub_slot_addr(void) { return &stub_slot; }
__attribute__((naked, optimize("O1"))) int stub_add(int a, int b)
{
    __asm__ volatile("jmp *stub_slot(%rip)");
}
