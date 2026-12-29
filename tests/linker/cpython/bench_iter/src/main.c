/* Benchmark: the items of a Python generator, through a function pointer (next)
 * and through a by-value struct with a fixed-capacity array (value). Prints
 * microseconds per call; LINKPY_BENCH_CALLS sets the iteration count, and an
 * argument picks one shape. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "bench.py.h"

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static struct fixed fixed;
static int ok = 1;

static void take(struct chunk c, size_t size)
{
    ok &= c.kind == CHUNK_DATA && c.u.data.len == size;
    free(c.u.data.data);
}

#define BENCH(label, n, stmt)                                                   \
    do {                                                                        \
        if (argc > 1 && strcmp(argv[1], label) != 0)                            \
            break;                                                              \
        for (int i = 0; i < 100; i++) { stmt; }                                 \
        double t0 = now();                                                      \
        for (int i = 0; i < (n); i++) { stmt; }                                 \
        printf("bench %s: %.3f us/call (%d calls)\n", label,                    \
               (now() - t0) / (n) * 1e6, (n));                                  \
    } while (0)

int main(int argc, char **argv)
{
    const char *env = getenv("LINKPY_BENCH_CALLS");
    int n = env != NULL ? atoi(env) : 20000;
    if (n < 1)
        n = 1;

    struct stream full = open_stream(CAPACITY), empty = open_stream(0);
    BENCH("next64k", n, take(full.u.next(), CAPACITY));
    BENCH("value64k", n, (fixed = next_fixed(CAPACITY), ok &= fixed.len == CAPACITY));
    BENCH("next0", n, take(empty.u.next(), 0));
    BENCH("value0", n, (fixed = next_fixed(0), ok &= fixed.len == 0));
    BENCH("open", n, linkpy_release(open_stream(0).u.next));
    linkpy_release(full.u.next);
    linkpy_release(empty.u.next);
    printf("bench results %s\n", ok ? "ok" : "WRONG");
    return ok ? 0 : 1;
}
