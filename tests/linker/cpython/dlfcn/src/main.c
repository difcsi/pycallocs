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
    void *app = dlopen("app.py", RTLD_LAZY), *web = dlopen("shop.web.py", RTLD_LAZY);
    CHECK(app != NULL && web != NULL && dlerror() == NULL);
    CHECK(dlopen("missing.py", RTLD_LAZY) == NULL);
    CHECK(error_is("ModuleNotFoundError: No module named 'missing'"));
    CHECK(dlopen("raising.py", RTLD_LAZY) == NULL && error_is("ValueError: not today"));
    CHECK(dlopen("./app.py", RTLD_LAZY) == NULL);
    CHECK(error_is("./app.py: a Python module is opened by its name, not by a path"));

    CHECK(dlsym(app, "f") != NULL && dlsym(app, "Thing") != NULL && dlsym(app, "nothing") != NULL);
    CHECK(dlsym(app, "number") != NULL && dlsym(app, "items") != NULL && dlsym(web, "name") != NULL);
    CHECK(dlsym(dlsym(app, "thing"), "method") != NULL && dlerror() == NULL);
    CHECK(dlsym(app, "x") == NULL && error_is("AttributeError: module 'app' has no attribute 'x'"));

    void *sys = dlopen("sys.py", RTLD_LAZY);
    CHECK(dlsym(dlsym(sys, "path"), "insert") != NULL);
    CHECK(dlsym(dlsym(sys, "pth"), "remove") == NULL && error_is("AttributeError: module 'sys' has no attribute 'pth'"));
    CHECK(dlsym(RTLD_DEFAULT, "remove") == (void *) remove);
    CHECK(dlclose(sys) == 0 && dlclose(web) == 0 && dlclose(app) == 0);
    return 0;
}

static int again(void)
{
    void *app = dlopen("app.py", RTLD_LAZY), *thing = dlsym(app, "thing");
    void *f = dlsym(app, "f"), *items = dlsym(app, "items"), *method = dlsym(thing, "method");
    void *pattern = dlsym(app, "pattern"), *match = dlsym(pattern, "match");
    const size_t before = mallinfo2().uordblks;
    for (int i = 0; i < 100000; i++)
        CHECK(dlsym(app, "f") == f && dlsym(app, "items") == items && dlsym(thing, "method") == method
              && dlsym(pattern, "match") == match);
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

#define UNCAST(name) \
    "linkpy: ERROR: " name " was called, but has no type: no header of its module declares it, and it was not cast with linkpy_cast\n"
static int without_cast(void)
{
    void *app = dlopen("app.py", RTLD_LAZY), *sys = dlopen("sys.py", RTLD_LAZY);
    const char *want = UNCAST("app.f");
    uncast = dlsym(app, "f");
    CHECK(aborts(as_void, want) && aborts(as_int, want) && aborts(as_double, want) && aborts(as_struct, want));
    uncast = dlsym(dlsym(sys, "path"), "insert");
    CHECK(aborts(as_void, UNCAST("sys.path.insert")));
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
        void *app = dlopen("app.py", RTLD_LAZY);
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

static int casts(void)
{
    typedef int only_here(int a, int b);
    void *app = dlopen("app.py", RTLD_LAZY), *sys = dlopen("sys.py", RTLD_LAZY), *f = dlsym(app, "f");
    of_two *subtract = linkpy_cast(f, of_two), *subtract_too = linkpy_cast(f, of_two);
    try_two *try_subtract = linkpy_cast(f, try_two), *try_boom = linkpy_cast(dlsym(app, "boom"), try_two);
    CHECK(subtract != NULL && subtract_too != NULL && try_subtract != NULL && try_boom != NULL);
    CHECK(subtract(7, 5) == 2 && subtract_too(5, 7) == -2);
    CHECK(try_subtract(7, 5).kind == NUMBER && try_subtract(7, 5).u.number == 2 && try_boom(7, 5).kind == NO_ANSWER);
    linkpy_release(subtract_too);
    linkpy_release(try_boom);

    void *path = dlsym(sys, "path");
    insert *insert_path = linkpy_cast(dlsym(path, "insert"), insert);
    count *length = linkpy_cast(dlsym(path, "__len__"), count);
    CHECK(insert_path != NULL && length != NULL);
    const int before = length();
    insert_path(0, "/somewhere");
    CHECK(length() == before + 1);
    linkpy_release(insert_path);
    linkpy_release(length);

    CHECK(linkpy_cast(dlsym(app, "items"), count) == NULL && error_is("TypeError: 'list' object is not callable"));
    CHECK(linkpy_cast(dlsym(app, "nothing"), count) == NULL && error_is("TypeError: 'NoneType' object is not callable"));
    CHECK(linkpy_cast(f, only_here) == NULL && error_is("only_here is not a function typedef of a stub header"));
    CHECK(linkpy_cast(dlsym(dlsym(app, "x"), "y"), count) == NULL);
    CHECK(error_is("AttributeError: module 'app' has no attribute 'x'"));
    CHECK(linkpy_cast(NULL, count) == NULL && error_is("linkpy_cast: NULL is no symbol"));
    CHECK(linkpy_cast(path + 1, count) == NULL && error_is("linkpy_cast: not a symbol or object of LinkPy's"));

    CHECK(dlclose(sys) == 0 && dlclose(app) == 0);
    CHECK(subtract(9, 1) == 8 && try_subtract(9, 1).u.number == 8);
    linkpy_release(subtract);
    linkpy_release(try_subtract);
    return 0;
}

static void note_status(void *status, struct text text) { snprintf(status, 32, "%.*s", (int) text.len, text.data); }

static int wsgi(void)
{
    char status[32] = "";
    void *app = dlopen("app.py", RTLD_LAZY);
    handler *web = linkpy_cast(dlsym(app, "web"), handler);
    CHECK(web != NULL && dlclose(app) == 0);
    const struct item items[] = {{{"PATH", 4}, {"/x", 2}}};
    struct reply reply = web((struct environ) {items, 1}, (struct start) {note_status, status});
    CHECK(strcmp(status, "200 /x") == 0 && reply.kind == REPLY_BODY);
    linkpy_release(web);
    CHECK(closed() == 0);
    struct chunk one = reply.u.next(), two = reply.u.next();
    CHECK(one.kind == CHUNK_DATA && two.kind == CHUNK_DATA && memcmp(two.u.data.data, "two", 3) == 0);
    CHECK(reply.u.next().kind == CHUNK_END);
    free(one.u.data.data);
    free(two.u.data.data);
    linkpy_release(reply.u.next);
    CHECK(closed() == 1);
    return 0;
}

static int objects(void)
{
    void *app = dlopen("app.py", RTLD_LAZY);
    make *new_thing = linkpy_cast(dlsym(app, "Thing"), make), *nothing = linkpy_cast(dlsym(app, "make_nothing"), make);
    make *boom = linkpy_cast(dlsym(app, "boom"), make), *make_f = linkpy_cast(dlsym(app, "make_f"), make);
    linkpy_object thing = new_thing(), other = new_thing();
    CHECK(thing != NULL && other != NULL && thing != other);
    make *method = linkpy_cast(dlsym(thing, "method"), make);
    CHECK(method != NULL && dlclose(thing) != 0 && error_is("app.Thing() was not opened with dlopen"));
    linkpy_release(thing);
    CHECK(dlsym(other, "gone") == NULL && error_is("AttributeError: 'Thing' object has no attribute 'gone'"));
    linkpy_release(other);
    linkpy_object text = method();
    CHECK(text != NULL && dlsym(text, "upper") != NULL);
    linkpy_release(text);
    linkpy_release(method);

    linkpy_object none = nothing();
    CHECK(none != NULL && linkpy_cast(none, make) == NULL && error_is("TypeError: 'NoneType' object is not callable"));
    none = nothing();
    CHECK(nothing() == none);
    linkpy_release(none);
    CHECK(dlsym(none, "__class__") != NULL && dlsym(none, "nope") == NULL
          && error_is("AttributeError: 'NoneType' object has no attribute 'nope'"));
    linkpy_release(none);
    CHECK(boom() == NULL && linkpy_cast(NULL, make) == NULL && error_is("ValueError: boom"));

    /* The same object twice, which the module has too. */
    linkpy_object f = make_f(), again = make_f();
    of_two *subtract = linkpy_cast(f, of_two);
    linkpy_release(f);
    of_two *subtract_too = linkpy_cast(again, of_two);
    linkpy_release(again);
    CHECK(f == again && subtract != NULL && subtract_too != NULL && subtract(3, 1) == 2 && subtract_too(3, 1) == 2);
    CHECK(linkpy_cast(again, of_two) == NULL && dlerror() != NULL);
    linkpy_release(subtract);
    linkpy_release(subtract_too);

    linkpy_release(new_thing);
    linkpy_release(nothing);
    linkpy_release(boom);
    linkpy_release(make_f);
    CHECK(dlclose(app) == 0);
    return 0;
}

#define OBJECT(name, address) {{name, sizeof name - 1}, {ANY_OBJECT, {.object = address}}}

static int passed_on(void)
{
    void *app = dlopen("app.py", RTLD_LAZY), *sys = dlopen("sys.py", RTLD_LAZY);
    check_all *check = linkpy_cast(dlsym(app, "check_all"), check_all);
    make *make_items = linkpy_cast(dlsym(app, "make_items"), make);
    is_items *are_items = linkpy_cast(dlsym(app, "is_items"), is_items);
    const linkpy_object items = make_items();
    const struct any_item all[] = {
        OBJECT("err", dlsym(sys, "stderr")), OBJECT("f", dlsym(app, "f")), OBJECT("Thing", dlsym(app, "Thing")),
        OBJECT("nothing", dlsym(app, "nothing")), OBJECT("null", NULL), OBJECT("items", items),
        {{"text", 4}, {ANY_TEXT, {.text = {"text", 4}}}},
    };
    CHECK(check((struct any_items) {all, sizeof all / sizeof *all}));

    /* The module had them too, and is closed. */
    CHECK(dlsym(app, "items") == (void *) items && are_items(items) && dlclose(app) == 0 && are_items(items));
    CHECK(dlsym(items, "append") != NULL && !are_items(NULL));
    linkpy_release(items);
    linkpy_release(check);
    linkpy_release(make_items);
    linkpy_release(are_items);
    CHECK(dlclose(sys) == 0);
    return 0;
}

static linkpy_object visited(void *method, linkpy_object object)
{
    void *symbol = dlsym(object, "method");
    if (method != NULL)
        *(make **) method = linkpy_cast(symbol, make);
    return object;
}

static int argument(void)
{
    void *app = dlopen("app.py", RTLD_LAZY);
    visit *visit_thing = linkpy_cast(dlsym(app, "visit"), visit);
    for (int i = 0; i < 3; i++)
    {
        make *method = NULL;
        CHECK(visit_thing((struct visitor) {visited, NULL}) == 3);
        CHECK(visit_thing((struct visitor) {visited, &method}) == 1 && method != NULL);
        linkpy_object text = method();
        CHECK(text != NULL);
        linkpy_release(text);
        linkpy_release(method);
    }
    linkpy_release(visit_thing);
    CHECK(dlclose(app) == 0);
    return 0;
}

/* What C releases in a function called from Python it can still return. */
static linkpy_object released(void *made, linkpy_object object)
{
    linkpy_object new = (*(make **) made)();
    (void) object;
    linkpy_release(new);
    return new;
}

static int returned(void)
{
    void *app = dlopen("app.py", RTLD_LAZY);
    visit *visit_new = linkpy_cast(dlsym(app, "visit_new"), visit);
    make *make_new = linkpy_cast(dlsym(app, "make_new"), make);
    for (int i = 0; i < 1000; i++)
        CHECK(visit_new((struct visitor) {released, &make_new}) == 1);
    linkpy_release(visit_new);
    linkpy_release(make_new);
    CHECK(dlclose(app) == 0);
    return 0;
}

/* From object to object, giving each back. */
static int chain(void)
{
    void *app = dlopen("app.py", RTLD_LAZY), *next = dlsym(app, "node");
    step *first = linkpy_cast(dlsym(next, "step"), step);
    linkpy_object node = first();
    linkpy_release(first);
    const size_t before = mallinfo2().uordblks;
    for (int i = 0; i < 4000; i++)
    {
        step *forward = linkpy_cast(dlsym(node, "step"), step);
        linkpy_release(node);
        CHECK(forward != NULL && (node = forward()) != NULL);
        linkpy_release(forward);
        CHECK((next = dlsym(next, "next")) != NULL);
    }
    linkpy_release(node);
    CHECK(mallinfo2().uordblks < before + (1 << 20) && dlclose(app) == 0);
    return 0;
}

static int cast_references(void)
{
    const int before = refs();
    for (int i = 0; i < 1000; i++)
    {
        void *app = dlopen("app.py", RTLD_LAZY);
        make *make_f = linkpy_cast(dlsym(app, "make_f"), make);
        linkpy_object f = make_f();
        of_two *subtract = linkpy_cast(f, of_two);
        dlclose(app);
        CHECK(subtract(i, 1) == i - 1);
        linkpy_release(f);
        linkpy_release(subtract);
        linkpy_release(make_f);
    }
    CHECK(refs() == before);
    return 0;
}

static void *left_open;
static of_two *left_cast[2];
static linkpy_object left_object[2];
static void close_left(void)
{
    linkpy_release(left_cast[0]);
    linkpy_release(left_object[0]);
    if (dlclose(left_open) != 0 || dlsym(left_open, "f") == NULL)
        _exit(1);
}
static void after_python(void)
{
    linkpy_release(left_cast[1]);
    linkpy_release(left_object[1]);
    if (dlsym(left_open, "f") != NULL || !error_is("f: Python is not running") || dlclose(left_open) != 0
        || linkpy_cast(left_open, make) != NULL || !error_is("linkpy_cast: Python is not running")
        || dlopen("app.py", RTLD_LAZY) != NULL || !error_is("app.py: Python is not running"))
        _exit(1);
}

int main(void)
{
    TRY(libraries);
    TRY(modules);
    TRY(again);
    TRY(without_cast);
    TRY(casts);
    TRY(wsgi);
    TRY(objects);
    TRY(chain);
    TRY(passed_on);
    TRY(argument);
    TRY(returned);
    TRY(libraries);
    TRY(references);
    TRY(cast_references);

    left_open = dlopen("app.py", RTLD_LAZY);
    make *make_f = linkpy_cast(dlsym(left_open, "make_f"), make);
    for (int i = 0; i < 2; i++)
    {
        left_cast[i] = linkpy_cast(dlsym(left_open, "f"), of_two);
        left_object[i] = make_f();
        CHECK(left_cast[i] != NULL && left_object[i] != NULL);
    }
    CHECK(dlopen("app.py", RTLD_LAZY) == left_open);
    atexit(close_left);
    void *helper = dlopen("libdlfcn_helper.so", RTLD_NOW);
    ((void (*)(void (*)(void))) dlsym(helper, "dlfcn_at_end"))(after_python);
    printf("dlfcn: ok\n");
    return 0;
}
