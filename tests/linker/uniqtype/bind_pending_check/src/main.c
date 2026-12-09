#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

// A dlopen()ed stub library whose module lacks one of its functions: the
// link-time check runs at its bind, and linkpy_uq_bind_pending hands back
// the check's report, each line ready to print, rather than a call aborting.
// With "unfinished", run with an interpreter the check cannot start: the
// report is then that the check did not finish, after whatever it printed.
int main(int argc, char **argv)
{
    int unfinished = argc > 1 && !strcmp(argv[1], "unfinished");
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
    char buf[4096];
    int r = bind_pending(buf, sizeof buf);
    printf("bind_pending: %d:\n%s\n", r, r ? buf : "");
    if (unfinished)
    {
        if (r != 1 || !strstr(buf, "linkpy: ERROR: refusing to call into libinit.so: "
                                   "the check of its Python functions did not finish ("))
            return 1;
    }
    else if (r != 1 || !strstr(buf, "linkpy: ERROR: gone.absent: module gone has no function absent\n")
        || !strstr(buf, "linkpy: ERROR: refusing to call into libinit.so: 1 of 2 "))
        return 1;
    // The interpreter's own stderr comes first when the check did not finish.
    for (const char *line = buf; line && !unfinished;
         line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
        if (strncmp(line, "linkpy: ", 8) != 0)
        {
            printf("not a linkpy line: %s\n", line);
            return 1;
        }
    if (buf[strlen(buf) - 1] == '\n')
        return 1;
    // Reported once; nothing is pending any more.
    if (bind_pending(buf, sizeof buf) != 0)
        return 1;
    printf("ok\n");
    return 0;
}
