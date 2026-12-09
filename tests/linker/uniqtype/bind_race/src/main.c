#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

// One thread calls linkpy_uq_bind_pending, another linkpy_uq_refuse, over
// and over, while main dlopen()s a stub library, whose constructor binds it
// under the loader's lock. Neither may take that library's lock before its
// bind is done and then wait for the loader's (dladdr), or the three
// deadlock. A deadlock shows as a timeout.

static atomic_bool done;
static int (*bind_pending)(char *, size_t);
static void (*refuse)(void *, const char *);
static void *init;

static void *pending(void *arg)
{
    (void) arg;
    char buf[256];
    while (!atomic_load(&done))
        bind_pending(buf, sizeof buf);
    return NULL;
}

static void *refusing(void *arg)
{
    (void) arg;
    while (!atomic_load(&done))
        refuse(init, "refused by the test");
    return NULL;
}

int main(void)
{
    // libinit.so's runtime is libother.so's: its bind_pending and refuse
    // see libother.so's bind.
    init = dlopen("./libinit.so", RTLD_NOW | RTLD_LOCAL);
    if (!init || !(bind_pending = (int (*)(char *, size_t)) dlsym(init, "linkpy_uq_bind_pending"))
        || !(refuse = (void (*)(void *, const char *)) dlsym(init, "linkpy_uq_refuse")))
    {
        fprintf(stderr, "cannot load libinit.so: %s\n", dlerror());
        return 1;
    }
    pthread_t t[2];
    pthread_create(&t[0], NULL, pending, NULL);
    pthread_create(&t[1], NULL, refusing, NULL);
    void *other = dlopen("./libother.so", RTLD_NOW | RTLD_LOCAL);
    atomic_store(&done, 1);
    pthread_join(t[0], NULL);
    pthread_join(t[1], NULL);
    int (*sub)(int, int) = other ? (int (*)(int, int)) dlsym(other, "sub") : NULL;
    if (!sub)
    {
        fprintf(stderr, "cannot load libother.so: %s\n", dlerror());
        return 1;
    }
    // Bound, and not refused: refuse named libinit.so.
    printf("sub: %d\n", sub(3, 1));
    printf("ok\n");
    return 0;
}
