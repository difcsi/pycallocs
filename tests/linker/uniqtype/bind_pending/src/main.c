#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

// A dlopen()ed stub library's refusal is not its constructor's to make: the
// dlopen returns, and linkpy_uq_bind_pending (binding it now if it was
// deferred) hands the error back instead of aborting, so a host can refuse
// it. With "call", a call into it afterwards aborts with the same error.
int main(int argc, char **argv)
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
    if (argc > 1 && !strcmp(argv[1], "call"))
    {
        fflush(stdout);
        int (*good)(int) = (int (*)(int)) dlsym(h, "good");
        printf("Result: %d\n", good ? good(1) : -1);
    }
    return 0;
}
