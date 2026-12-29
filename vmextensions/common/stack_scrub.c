/* Clearing the dead stack below a VM entry point (handle_query.h, SS_SCRUBBED). */
#include "handle_query.h"

#ifdef SS_HAVE_ALASKA
int ss_raw_seen;
__thread char ss_joined __attribute__((tls_model("initial-exec")));

/* The deepest foreign call or proxy access the tests make uses under 7 KiB of
 * stack below its entry point, after the first call of a function proxy (which
 * loads metadata, ~260 KiB, once). Dead by definition, so a signal handler that
 * runs on it meanwhile does no harm. */
#define SS_SCRUB_BYTES 8192

__attribute__((noinline)) void ss_scrub_dead_stack(void)
{
	char dead[SS_SCRUB_BYTES];
	__builtin_memset(dead, 0, sizeof dead);
	__asm__ volatile("" : : "r"(dead) : "memory");
}
#endif
