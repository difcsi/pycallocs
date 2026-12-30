#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "helper.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)

static int replies(handler *f, int times, const char *want)
{
    const struct reply r = f((struct request) {{"/a", 2}, 7}, times);
    const int same = r.kind == REPLY_DATA && r.u.data.len == strlen(want) && memcmp(r.u.data.data, want, r.u.data.len) == 0;
    if (!same)
        printf("kind %d, %.*s\n", r.kind, r.kind == REPLY_DATA ? (int) r.u.data.len : 0, r.u.data.data);
    else
        free(r.u.data.data);
    return same;
}

int main(void)
{
    CHECK(!started());
    void *app = dlopen("app.py", RTLD_NOW);
    if (app == NULL)
        printf("%s\n", dlerror());
    CHECK(app != NULL && started());

    handler *by_hints = dlsym(app, "by_hints"), *variable = dlsym(app, "application");
    CHECK(by_hints != NULL && variable != NULL);
    CHECK(replies(by_hints, 2, "/a7/a7") && replies(variable, 1, "variable"));
    factory *make = dlsym(app, "make");
    CHECK(make != NULL);
    handler *made = make(1);
    CHECK(made != NULL && replies(made, 1, "mademade"));
    linkpy_release(made);

    two *add = dlsym(app, "add");
    CHECK(add != NULL && add(2, 3) == 5);
    move *moved = dlsym(app, "moved");
    CHECK(moved != NULL);
    const struct Point p = moved((struct Point) {1, 2.5}, 2);
    CHECK(p.x == 3 && p.y == 4.5);

    CHECK(dlsym(app, "unhinted") == NULL);
    const char *error = dlerror();
    CHECK(error != NULL && strstr(error, "app.unhinted is not declared in ") != NULL);
    CHECK(dlclose(app) == 0);
    printf("ok\n");
    return 0;
}
