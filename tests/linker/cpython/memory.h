#ifndef MEMORY_H
#define MEMORY_H

/* The memory in use, to see what 1000 rounds leave after a warm-up. Alaska has a heap of
 * its own and collects every 50 ms: there it is the process's, which first grows by the
 * garbage of that time. */
#include <malloc.h>
#include <stdio.h>
#include <unistd.h>

#ifdef WITH_ALASKA
enum { WARM_UP = 1000, GROWTH = 8 << 20 };
#else
enum { WARM_UP = 100, GROWTH = 1 << 20 };
#endif

/* In each round: lets it collect, else the garbage peaks higher the longer the test runs. */
static void round_of(int i)
{
#ifdef WITH_ALASKA
    if (i % 100 == 0)
        usleep(120000);
#else
    (void) i;
#endif
}

static size_t memory_in_use(void)
{
#ifdef WITH_ALASKA
    size_t pages = 0;
    usleep(300000);
    FILE *f = fopen("/proc/self/statm", "r");
    if (f == NULL || fscanf(f, "%*s %zu", &pages) != 1)
        return 0;
    fclose(f);
    return pages * 4096;
#else
    const struct mallinfo2 m = mallinfo2();
    return m.uordblks + m.hblkhd;
#endif
}

#endif
