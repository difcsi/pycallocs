#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>

// Two threads make the first calls into a dlopen()ed stub library, which
// binds then (uqcore.hpp's defer), while a third dlopen()s another one,
// whose constructor defers under the loader's lock. The binds and the
// deferral must not wait on each other.

static int (*add)(int, int);

static void *caller(void *arg)
{
    long i = (long) arg;
    return (void *) (long) (add((int) i, 1) == i + 1);
}

static void *loader(void *arg)
{
    (void) arg;
    return dlopen("./libother.so", RTLD_NOW | RTLD_LOCAL);
}

int main(void)
{
    void *h = dlopen("./libinit.so", RTLD_NOW | RTLD_LOCAL);
    if (!h || !(add = (int (*)(int, int)) dlsym(h, "add")))
    {
        fprintf(stderr, "cannot load libinit.so: %s\n", dlerror());
        return 1;
    }
    // librunt's dladdr aborts when the process's first dladdr runs while
    // another thread is in dlopen; the first bind calls dladdr.
    Dl_info info;
    dladdr((void *) main, &info);

    pthread_t t[3];
    pthread_create(&t[0], NULL, caller, (void *) 1L);
    pthread_create(&t[1], NULL, caller, (void *) 2L);
    pthread_create(&t[2], NULL, loader, NULL);
    void *r[3];
    for (int i = 0; i < 3; ++i)
        pthread_join(t[i], &r[i]);
    if (!r[0] || !r[1] || !r[2])
    {
        fprintf(stderr, "failed: add %p %p, libother.so %p\n", r[0], r[1], r[2]);
        return 1;
    }
    printf("ok\n");
    return 0;
}
