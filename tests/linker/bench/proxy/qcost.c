/* Cost of one liballocs query, from C: loops of n calls, timed with the
 * in-process counters of pcount.c. Called once per loop through ctypes. */
#include <stdint.h>
#include <stdlib.h>
struct allocator; struct uniqtype; struct liballocs_err;
struct liballocs_err *__liballocs_get_alloc_info(const void *obj, struct allocator **out_allocator,
    const void **out_alloc_start, unsigned long *out_alloc_size_bytes,
    struct uniqtype **out_alloc_uniqtype, const void **out_alloc_site);
int __liballocs_register_gc_policy(void (*addref)(const void *, const void **),
    void (*delref)(const void *, const void **));
int __liballocs_attach_lifetime_policy(int policy_id, const void *obj);
void __liballocs_detach_lifetime_policy(int policy_id, const void *obj);
static void noop_ref(const void *t, const void **f) {}
static int pid = -1;
void q_alloc_info(void *p, long n)
{
    struct allocator *a; const void *s; struct uniqtype *t;
    for (long i = 0; i < n; ++i) { __liballocs_get_alloc_info(p, &a, &s, NULL, &t, NULL); __asm__ volatile("" ::: "memory"); }
}
void q_alloc_info_sized(void *p, long n)  /* as addrproxy_initlength asks */
{
    struct allocator *a; const void *s; unsigned long sz;
    for (long i = 0; i < n; ++i) { __liballocs_get_alloc_info(p, &a, &s, &sz, NULL, NULL); __asm__ volatile("" ::: "memory"); }
}
void q_attach_detach(void *p, long n)
{
    if (pid < 0) pid = __liballocs_register_gc_policy(noop_ref, noop_ref);
    for (long i = 0; i < n; ++i) { __liballocs_attach_lifetime_policy(pid, p); __liballocs_detach_lifetime_policy(pid, p); }
}
void q_getenv(long n)
{
    for (long i = 0; i < n; ++i) { volatile char *e = getenv("PYC_DBG"); (void) e; }
}
void q_empty(void *p, long n) { for (long i = 0; i < n; ++i) __asm__ volatile("" ::: "memory"); }
