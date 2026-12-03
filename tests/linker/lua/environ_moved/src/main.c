#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "envmod.lua.h"

extern char **environ;

int main(void)
{
    /* Move the environment to the heap and overwrite the original strings,
     * the way a server reuses that memory for its process title, before the
     * init library is loaded: this program's getenv still finds LUA_PATH. */
    int n = 0;
    while (environ[n] != NULL)
        n++;
    char **moved = calloc(n + 1, sizeof *moved);
    for (int i = 0; i < n; i++) {
        moved[i] = strdup(environ[i]);
        memset(environ[i], 'x', strlen(environ[i]));
    }
    environ = moved;

    void *lib = dlopen("libinit.so", RTLD_NOW | RTLD_GLOBAL);
    if (lib == NULL) {
        fprintf(stderr, "dlopen: %s\n", dlerror());
        return 1;
    }
    int (*fn)(void) = (int (*)(void)) dlsym(lib, "answer");
    if (fn == NULL) {
        fprintf(stderr, "dlsym: %s\n", dlerror());
        return 1;
    }
    int r = fn();
    printf("answer: %d\n", r);
    return r == 42 ? 0 : 1;
}
