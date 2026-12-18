#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <unistd.h>

// The auditor's answer for one path is not another's: ./libinit.so is a
// uniqtype-mode library in one directory and a JIT-mode one in another, and
// only the first loads as itself. la_objsearch called directly, as the loader
// would for a candidate path (a dlopen of the same name would be the loaded one).
// Usage: main <audit.so> <uniqtype dir> <JIT dir>
int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    void *audit = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (audit == NULL)
    {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    unsigned (*version)(unsigned) = (unsigned (*)(unsigned)) dlsym(audit, "la_version");
    char *(*search)(const char *, uintptr_t *, unsigned) =
        (char *(*)(const char *, uintptr_t *, unsigned)) dlsym(audit, "la_objsearch");
    version(LAV_CURRENT);
    static const char name[] = "./libinit.so";
    uintptr_t cookie = 0;
    if (chdir(argv[2]) != 0 || search(name, &cookie, LA_SER_LIBPATH) != name)
    {
        fprintf(stderr, "the uniqtype-mode %s/libinit.so was redirected\n", argv[2]);
        return 1;
    }
    if (chdir(argv[3]) != 0 || search(name, &cookie, LA_SER_LIBPATH) == name)
    {
        fprintf(stderr, "the JIT-mode %s/libinit.so loads as itself\n", argv[3]);
        return 1;
    }
    puts("each directory's libinit.so decided for itself");
    return 0;
}
