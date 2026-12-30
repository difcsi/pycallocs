#include <stdio.h>
#include "types.py.h"

int main(void)
{
    void *math = dlopen("math.py", RTLD_LAZY);
    rounded *floor = linkpy_cast(dlsym(math, "floor"), rounded);
    if (floor == NULL)
    {
        printf("dlfcn_types: %s\n", dlerror());
        return 1;
    }
    const int ok = floor(2.5) == 2 && floor(-2.5) == -3;
    linkpy_release(floor);
    dlclose(math);
    printf("dlfcn_types: %s\n", ok ? "ok" : "wrong result");
    return !ok;
}
