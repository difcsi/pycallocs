#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "home.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)

static int is(void *module, const char *function, const char *want)
{
    get *f = linkpy_cast(dlsym(module, function), get);
    const struct text t = f();
    const int same = t.kind == TEXT && t.u.text.len == strlen(want) && memcmp(t.u.text.data, want, t.u.text.len) == 0;
    if (!same)
        printf("%s: %.*s, not %s\n", function, (int) t.u.text.len, t.u.text.data, want);
    linkpy_release(t.u.text.data);
    linkpy_release(f);
    return same;
}

int main(void)
{
    const char *which = getenv("HOME_CASE"), *home = getenv("HOME_DIR");
    if (strcmp(which, "none") == 0) {
        CHECK(setenv("LC_ALL", "C", 1) == 0 && unsetenv("LC_CTYPE") == 0);
        CHECK(dlopen("sys.py", RTLD_LAZY) != NULL && getenv("LC_CTYPE") == NULL);
    } else if (strcmp(which, "late") == 0) {
        CHECK(dlopen("sys.py", RTLD_LAZY) != NULL);
        CHECK(linkpy_python_home(home) == -1);
        const char *error = dlerror();
        CHECK(error != NULL && strcmp(error, "linkpy_python_home: Python has started already") == 0);
    } else if (strcmp(which, "wrong") == 0) {
        CHECK(linkpy_python_home(home) == 0);
        for (int i = 0; i < 2; i++) {
            CHECK(dlopen("sys.py", RTLD_LAZY) == NULL);
            const char *error = dlerror();
            const char *start = "sys.py: Python does not start: ";
            CHECK(error != NULL && strncmp(error, start, strlen(start)) == 0 && strlen(error) > strlen(start) + 5);
        }
        CHECK(linkpy_python_home(home) == -1 && dlerror() != NULL);
    } else {
        CHECK(linkpy_python_home("/nonexistent") == 0 && linkpy_python_home(home) == 0);
        void *module = dlopen("home.py", RTLD_LAZY);
        CHECK(module != NULL && is(module, "prefix", home));
        if (strcmp(which, "venv") == 0)
            CHECK(is(module, "name", "in the venv"));
    }
    printf("python_home %s: ok\n", which);
    return 0;
}
