#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

// A dlopen()ed stub library is bound at its first call (uqcore.hpp's defer),
// too late to refuse the load. linkpy_uq_bind_pending binds it now and
// hands the error back instead of aborting, so a host can refuse it.
int main(void)
{
    void *h = dlopen("./libinit.so", RTLD_NOW | RTLD_LOCAL);
    if (!h)
    {
        fprintf(stderr, "cannot load libinit.so: %s\n", dlerror());
        return 1;
    }
    int (*bind_pending)(char *, size_t) = (int (*)(char *, size_t)) dlsym(h, "linkpy_uq_bind_pending");
    if (!bind_pending)
    {
        fprintf(stderr, "no linkpy_uq_bind_pending: %s\n", dlerror());
        return 1;
    }
    char buf[256];
    int r = bind_pending(buf, sizeof buf);
    printf("bind_pending: %d: %s\n", r, r ? buf : "");
    // Text to report as is.
    const char *want = "linkpy: ERROR: badunion.takes_union: parameter 1: union Number";
    if (r != 1 || strncmp(buf, want, strlen(want)) != 0)
        return 1;
    // Reported once; nothing is pending any more.
    if (bind_pending(buf, sizeof buf) != 0)
        return 1;
    printf("ok\n");
    return 0;
}
