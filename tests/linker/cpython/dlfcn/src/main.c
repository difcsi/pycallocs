#define _GNU_SOURCE
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include "server.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)
#define TRY(function) \
    do { if (function()) return 1; } while (0)

static int error_is(const char *want)
{
    const char *got = dlerror();
    const int same = got != NULL && strcmp(got, want) == 0 && dlerror() == NULL;
    if (!same)
        printf("dlerror: %s\n", got != NULL ? got : "NULL");
    return same;
}

static int modules(void)
{
    void *app = dlopen("app.py", RTLD_NOW), *web = dlopen("shop.web.py", RTLD_NOW);
    CHECK(app != NULL && web != NULL && dlerror() == NULL);
    CHECK(dlopen("missing.py", RTLD_NOW) == NULL);
    CHECK(error_is("ModuleNotFoundError: No module named 'missing'"));
    CHECK(dlopen("raising.py", RTLD_NOW) == NULL && error_is("ValueError: not today"));
    CHECK(dlopen("./app.py", RTLD_NOW) == NULL);
    CHECK(error_is("./app.py: a Python module is opened by its name, not by a path"));

    CHECK(dlsym(app, "f") != NULL && dlsym(app, "Thing") != NULL && dlsym(app, "nothing") != NULL);
    CHECK(dlsym(app, "number") != NULL && dlsym(app, "items") != NULL && dlsym(web, "name") != NULL);
    CHECK(dlsym(dlsym(app, "thing"), "method") != NULL && dlerror() == NULL);
    CHECK(dlsym(app, "x") == NULL && error_is("AttributeError: module 'app' has no attribute 'x'"));

    void *sys = dlopen("sys.py", RTLD_NOW);
    CHECK(dlsym(dlsym(sys, "path"), "insert") != NULL);
    CHECK(dlsym(dlsym(sys, "pth"), "remove") == NULL && error_is("AttributeError: module 'sys' has no attribute 'pth'"));
    CHECK(dlsym(RTLD_DEFAULT, "remove") == (void *) remove);
    CHECK(dlclose(sys) == 0 && dlclose(web) == 0 && dlclose(app) == 0);
    return 0;
}

static int again(void)
{
    void *app = dlopen("app.py", RTLD_NOW), *thing = dlsym(app, "thing");
    void *f = dlsym(app, "f"), *items = dlsym(app, "items"), *method = dlsym(thing, "method");
    const size_t before = mallinfo2().uordblks;
    for (int i = 0; i < 100000; i++)
        CHECK(dlsym(app, "f") == f && dlsym(app, "items") == items && dlsym(thing, "method") == method);
    CHECK(mallinfo2().uordblks < before + (1 << 20));

    replace_f(1);
    void *other = dlsym(app, "f");
    CHECK(other != NULL && other != f && other == dlsym(app, "other"));
    replace_f(0);
    CHECK(dlsym(app, "f") == f);

    CHECK(dlopen("app.py", RTLD_LAZY) == app && dlclose(app) == 0 && dlsym(app, "f") == f);
    CHECK(dlclose(f) != 0 && error_is("app.f was not opened with dlopen"));
    CHECK(dlclose(items) != 0 && error_is("app.items was not opened with dlopen"));
    CHECK(dlclose(app) == 0);
    return 0;
}

struct big { char bytes[100]; };
static void *uncast;
static void as_void(void) { ((void (*)(void)) uncast)(); }
static void as_int(void) { ((int (*)(int, long, char *)) uncast)(1, 2, NULL); }
static void as_double(void) { ((double (*)(double)) uncast)(1.5); }
static void as_struct(void) { struct big b = {{0}}; ((struct big (*)(struct big)) uncast)(b); }

static int aborts(void (*call)(void), const char *want)
{
    char got[256] = "";
    int out[2], status;
    if (pipe(out) != 0)
        return 0;
    const pid_t child = fork();
    if (child == 0)
    {
        prctl(PR_SET_DUMPABLE, 0);
        dup2(out[1], 2);
        call();
        _exit(0);
    }
    close(out[1]);
    for (size_t n = 0; n < sizeof got - 1;)
    {
        const ssize_t more = read(out[0], got + n, sizeof got - 1 - n);
        if (more <= 0)
            break;
        n += (size_t) more;
    }
    close(out[0]);
    waitpid(child, &status, 0);
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT && strcmp(got, want) == 0)
        return 1;
    printf("status %d: %s\n", status, got);
    return 0;
}

static int without_cast(void)
{
    void *app = dlopen("app.py", RTLD_NOW), *sys = dlopen("sys.py", RTLD_NOW);
    const char *want = "linkpy: ERROR: app.f was called without linkpy_cast\n";
    uncast = dlsym(app, "f");
    CHECK(aborts(as_void, want) && aborts(as_int, want) && aborts(as_double, want) && aborts(as_struct, want));
    uncast = dlsym(dlsym(sys, "path"), "insert");
    CHECK(aborts(as_void, "linkpy: ERROR: sys.path.insert was called without linkpy_cast\n"));
    CHECK(dlclose(app) == 0 && dlclose(sys) == 0);
    return 0;
}

static int libraries(void)
{
    void *m = dlopen("libm.so.6", RTLD_NOW);
    CHECK(m != NULL && ((double (*)(double)) dlsym(m, "floor"))(1.5) == 1.0);
    CHECK(dlsym(m, "no_such") == NULL && dlerror() != NULL && dlerror() == NULL && dlclose(m) == 0);

    void *helper = dlopen("libdlfcn_helper.so", RTLD_NOW);
    CHECK(helper != NULL && ((int (*)(void)) dlsym(helper, "dlfcn_helper"))() == 42 && dlclose(helper) == 0);
    void *program = dlopen(NULL, RTLD_NOW);
    CHECK(program != NULL && dlsym(program, "puts") == dlsym(RTLD_DEFAULT, "puts") && dlclose(program) == 0);
    CHECK(dlsym(RTLD_NEXT, "puts") != NULL && dlerror() == NULL);
    void *stubs = dlopen("libinit.so", RTLD_NOW);
    CHECK(stubs != NULL && dlsym(stubs, "refs") == (void *) refs && dlclose(stubs) == 0);
    CHECK(dlopen("libmissing.so", RTLD_NOW) == NULL && strstr(dlerror(), "libmissing.so") != NULL && dlerror() == NULL);
    return 0;
}

static void *rounds(void *ok)
{
    for (int i = 0; i < 1000; i++)
    {
        void *app = dlopen("app.py", RTLD_NOW);
        if (app == NULL || dlsym(app, "f") == NULL || dlsym(app, "items") == NULL
            || dlsym(dlsym(app, "thing"), "method") == NULL || dlclose(app) != 0)
            return NULL;
    }
    *(int *) ok = 1;
    return NULL;
}

static int references(void)
{
    int one = 0, two = 0;
    pthread_t a, b;
    const int before = refs();
    rounds(&one);
    CHECK(one && refs() == before);
    one = 0;
    pthread_create(&a, NULL, rounds, &one);
    pthread_create(&b, NULL, rounds, &two);
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    CHECK(one && two && refs() == before);
    return 0;
}

int main(void)
{
    TRY(libraries);
    TRY(modules);
    TRY(again);
    TRY(without_cast);
    TRY(libraries);
    TRY(references);
    printf("dlfcn: ok\n");
    return 0;
}
