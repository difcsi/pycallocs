#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "helper.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)
#define TRY(function) \
    do { if (function()) return 1; } while (0)

static int error_has(const char *a, const char *b)
{
    const char *got = dlerror();
    const int has = got != NULL && strstr(got, a) != NULL && strstr(got, b) != NULL && dlerror() == NULL;
    if (!has)
        printf("dlerror: %s\n", got != NULL ? got : "NULL");
    return has;
}

static int typed(void)
{
    void *app = dlopen("app.py", RTLD_NOW);
    if (app == NULL)
        printf("%s\n", dlerror());
    CHECK(app != NULL);
    two *add = dlsym(app, "add");
    CHECK(add != NULL && add(2, 3) == 5 && dlsym(app, "add") == (void *) add);
    two *cast = (two *) dlsym(app, "add");
    CHECK(cast == add);
    two *method = dlsym(app, "method"), *instance = dlsym(app, "instance");
    CHECK(method(2, 3) == 6 && instance(2, 3) == 5);
    make_two *class = dlsym(app, "Class");
    linkpy_object made = class(2, 3);
    CHECK(made != NULL && dlsym(made, "sum") != NULL && dlerror() == NULL);
    linkpy_release(made);
    swap *swapped = dlsym(app, "swapped");
    const struct pair p = swapped((struct pair) {4, "abc"});
    CHECK(p.first == 5 && memcmp(p.name, "abc", 4) == 0);

    CHECK(dlsym(add, "__call__") != NULL && dlsym(add, "__name__") != NULL && dlerror() == NULL);
    CHECK(is_add((linkpy_object) add));
    CHECK(is_number(dlsym(app, "number")));
    CHECK(linkpy_cast(dlsym(app, "number"), two) == NULL && error_has("TypeError: 'int' object is not callable", ""));

    two *shared = dlsym(app, "shared");
    one *as_one = dlsym(app, "shared_as_one");
    CHECK((void *) shared != (void *) as_one && shared(1, 2) == 3 && as_one(1) == 101);
    one *other = linkpy_cast(shared, one);
    CHECK(other != NULL && other(4) == 104 && (void *) other != (void *) as_one);
    linkpy_release(other);
    CHECK(as_one(1) == 101);

    linkpy_release(add);
    CHECK(add(2, 3) == 5);
    replace_add(1);
    two *now = dlsym(app, "add");
    CHECK(now != add && now(2, 3) == 6 && add(2, 3) == 5);
    replace_add(0);
    CHECK(dlclose(app) == 0);
    return 0;
}

static int failures(void)
{
    void *app = dlopen("app.py", RTLD_NOW);
    CHECK(dlsym(app, "undeclared") == NULL && error_has("app.undeclared is not declared in ", "/app.py-types.so"));
    CHECK(dlsym(app, "other_type") == NULL && error_has("app.other_type is declared in ", "which this program has no typedef for"));
    void *stale = dlopen("stale.py", RTLD_NOW);
    CHECK(dlsym(stale, "swapped") == NULL && error_has("/stale.py-types.so as struct pair (*)(struct pair), ", "but the program's swap has another struct, union or enum of that name"));
    CHECK(dlsym(stale, "thing") == NULL && error_has("/stale.py-types.so as struct strange, ", "but no header of this program declares a name of that type or a function that returns it"));
    CHECK(dlclose(stale) == 0);
    CHECK(dlsym(app, "gone") == NULL && error_has("AttributeError: module 'app' has no attribute 'gone'", ""));
    CHECK(dlsym(app, "absent") == NULL && error_has("AttributeError: module 'app' has no attribute 'absent'", ""));
    CHECK(dlclose(app) == 0 && !linkpy_is_handle(app));

    CHECK(dlopen("plain.py", RTLD_NOW) == NULL && error_has("plain: no types: ", "/plain.py-types.so does not exist, and the program declares none"));
    void *plain = dlopen("plain.py", RTLD_LAZY);
    one *f = linkpy_cast(dlsym(plain, "f"), one);
    CHECK(f != NULL && f(3) == 3);
    linkpy_release(f);
    CHECK(dlopen("plain.py", RTLD_NOW) == NULL && error_has("plain: no types: ", ""));
    CHECK(dlclose(plain) == 0 && !linkpy_is_handle(plain));
    CHECK(dlopen("sys.py", RTLD_NOW) == NULL && error_has("sys: no types: the program declares none", ""));

    const int flags[] = {RTLD_NOW, RTLD_LAZY};
    for (int i = 0; i < 2; i++)
    {
        CHECK(dlopen("broken.py", flags[i]) == NULL && error_has("/broken.py-types.so", "not a type library"));
        CHECK(dlopen("old.py", flags[i]) == NULL && error_has("/old.py-types.so", "not a type library"));
        CHECK(dlopen("foreign.py", flags[i]) == NULL && error_has("/foreign.py-types.so", "not a type library"));
    }
    return 0;
}

static int modules(void)
{
    void *math = dlopen("math.py", RTLD_NOW), *both = dlopen("both.py", RTLD_NOW);
    two *gcd = dlsym(math, "gcd"), *f = dlsym(both, "f");
    CHECK(gcd != NULL && gcd(12, 18) == 6 && f != NULL && f(1, 2) == 12);
    CHECK(dlsym(math, "lcm") == NULL && error_has("math.lcm is not declared by the program", ""));

    void *shop = dlopen("shop.py", RTLD_NOW), *web = dlopen("shop.web.py", RTLD_NOW);
    one *in_shop = dlsym(shop, "f"), *in_web = dlsym(web, "f");
    CHECK(in_shop(1) == 2 && in_web(1) == 3);
    CHECK(dlclose(math) == 0 && dlclose(both) == 0 && dlclose(shop) == 0 && dlclose(web) == 0);

    void *lazy = dlopen("app.py", RTLD_LAZY);
    two *add = dlsym(lazy, "add");
    CHECK(add(2, 3) == 5 && dlsym(lazy, "undeclared") != NULL);
    CHECK(dlopen("app.py", RTLD_NOW) == lazy && dlsym(lazy, "undeclared") == NULL && error_has("not declared in", ""));
    CHECK(dlclose(lazy) == 0 && dlsym(lazy, "undeclared") == NULL && error_has("not declared in", ""));
    CHECK(add(2, 3) == 5 && dlclose(lazy) == 0);
    void *replaced = dlopen("replaced.py", RTLD_NOW);
    CHECK(replaced != NULL && ((one *) dlsym(replaced, "f"))(1) == 4 && dlclose(replaced) == 0);
    lazy = dlopen("app.py", RTLD_LAZY);
    CHECK(dlsym(lazy, "undeclared") != NULL && dlclose(lazy) == 0);
    return 0;
}

static int functions(void)
{
    void *app = dlopen("app.py", RTLD_NOW);
    maker *make = dlsym(app, "make");
    two *f = make(0), *g = make(0);
    CHECK(f != NULL && g != NULL && f(2, 3) == 5 && g(3, 3) == 6 && dlsym(f, "close") != NULL && dlerror() == NULL);
    linkpy_release(f);
    CHECK(!linkpy_is_handle(f) && g(1, 1) == 2);
    linkpy_release(g);
    CHECK(closes() == 0);
    CHECK(make(1) == NULL && error_has("ValueError: no", ""));

    make_attempt *attempts = dlsym(app, "make_attempts");
    attempt *good = attempts(0), *five = attempts(2), *none = attempts(3);
    CHECK(good(4).kind == NUMBER && good(4).u.number == 4);
    CHECK(five != NULL && five(4).kind == FAILED && none != NULL && none(4).kind == FAILED);
    CHECK(dlsym(five, "__call__") == NULL && error_has("AttributeError", "__call__"));
    linkpy_release(good);
    linkpy_release(five);
    linkpy_release(none);

    maker_maker *make_maker = dlsym(app, "make_maker");
    maker *made = make_maker();
    f = made(0);
    linkpy_release(made);
    CHECK(f(2, 2) == 4);
    linkpy_release(f);

    const int before = refs();
    for (int i = 0; i < 1000; i++)
    {
        f = make(0);
        CHECK(f(i, 1) == i + 1);
        linkpy_release(f);
    }
    CHECK(refs() == before && dlclose(app) == 0 && dlerror() == NULL);
    return 0;
}

static void *look_up(void *app)
{
    for (int i = 0; i < 1000; i++)
    {
        two *add = dlsym(app, "add"), *shared = dlsym(app, "shared");
        one *as_one = dlsym(app, "shared_as_one");
        if (add(i, 1) != i + 1 || shared(i, 2) != i + 2 || as_one(i) != i + 100)
            return "wrong";
    }
    return NULL;
}

static int again(void)
{
    void *app = dlopen("app.py", RTLD_NOW), *result[2];
    pthread_t thread[2];
    for (int i = 0; i < 2; i++)
        CHECK(pthread_create(&thread[i], NULL, look_up, app) == 0);
    for (int i = 0; i < 2; i++)
        CHECK(pthread_join(thread[i], &result[i]) == 0 && result[i] == NULL);
    CHECK(dlclose(app) == 0);

    const int before = refs();
    for (int i = 0; i < 1000; i++)
    {
        app = dlopen("app.py", RTLD_NOW);
        CHECK(((two *) dlsym(app, "add"))(i, i) == 2 * i);
        CHECK(((one *) dlsym(app, "shared_as_one"))(i) == i + 100 && dlsym(app, "Class") != NULL && dlsym(app, "instance") != NULL);
        CHECK(dlopen("plain.py", RTLD_NOW) == NULL && dlerror() != NULL && dlclose(app) == 0);
    }
    CHECK(refs() == before);
    return 0;
}

int main(void)
{
    TRY(typed);
    TRY(failures);
    TRY(modules);
    TRY(functions);
    TRY(again);
    printf("typed_dlsym: ok\n");
    return 0;
}
