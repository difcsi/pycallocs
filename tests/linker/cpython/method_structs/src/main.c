#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "app.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)

static int error_has(const char *a, const char *b)
{
    const char *got = dlerror();
    const int has = got != NULL && strstr(got, a) != NULL && strstr(got, b) != NULL && dlerror() == NULL;
    if (!has)
        printf("dlerror: %s\n", got != NULL ? got : "NULL");
    return has;
}

static void *app;
static about *a_counter, *the_add;
static number *living, *references;

static int results(void)
{
    new_counter *make = dlsym(app, "make"), *same = dlsym(app, "same");
    const int before = living();
    struct counter *c = make(5);
    CHECK(c != NULL && c->add(2) == 7 && c->value() == 7 && living() == before + 1);
    linkpy_object twin = c->twin();
    CHECK(a_counter(twin) && a_counter((linkpy_object) c) && dlsym(c, "n") != NULL && dlerror() == NULL);
    linkpy_release(twin);
    linkpy_release(c);
    CHECK(living() == before && !linkpy_is_handle(c));

    struct counter *a = same(0), *b = same(0);
    CHECK(a != NULL && b != NULL && a != b && a->add(1) == 1 && b->value() == 1);
    CHECK(the_add((linkpy_object) a->add) && dlsym(a->add, "__name__") != NULL);
    linkpy_release(a);
    CHECK(b->add(-1) == 0);
    linkpy_release(b);

    CHECK(((new_counter *) dlsym(app, "make_incomplete"))(1) == NULL && error_has("AttributeError", "twin"));
    CHECK(((new_counter *) dlsym(app, "make_wrong"))(1) == NULL && error_has("TypeError: 'value' is not callable", ""));
    CHECK(((new_counter *) dlsym(app, "make_raising"))(1) == NULL && error_has("ValueError: no counter", ""));

    new_chain *make_chain = dlsym(app, "make_chain");
    struct chain *one = make_chain(2), *two = one->next();
    CHECK(two->value() == 3 && two->next() == NULL && error_has("AttributeError", "next"));
    linkpy_release(one);
    CHECK(two->value() == 3);
    linkpy_release(two);
    return 0;
}

static int names(void)
{
    struct counter *counter = dlsym(app, "counter");
    CHECK(counter != NULL && counter->value() == 0 && dlsym(app, "counter") == counter);
    struct counter_class *class = dlsym(app, "Counter");
    CHECK(class != NULL && class->add((linkpy_object) counter, 3) == 3 && class->value((linkpy_object) counter) == 3);
    CHECK(counter->add(-3) == 0);
    const struct words *words = dlsym(app, "words"), *made = ((new_words *) dlsym(app, "make_words"))();
    CHECK(words != NULL && words->delete(3) == -3 && words->throw() == 9);
    CHECK(made != NULL && made->delete(4) == -4 && made->throw() == 9);
    linkpy_release(made);
    CHECK(dlsym(app, "incomplete") == NULL && error_has("AttributeError", "twin"));
    linkpy_release(counter);
    linkpy_release(counter->add);
    CHECK(counter->value() == 0);

    ((replace *) dlsym(app, "replace_counter"))();
    struct counter *other = dlsym(app, "counter");
    CHECK(other != counter && other->value() == 50 && counter->value() == 0);
    ((replace *) dlsym(app, "replace_counter"))();

    CHECK(dlopen("app.py", RTLD_NOW) == app && dlclose(app) == 0 && counter->value() == 0);
    return 0;
}

static int shared(void)
{
    void *other = dlopen("other.py", RTLD_NOW);
    struct counter *here = dlsym(app, "counter"), *there = dlsym(other, "shared");
    CHECK(here != NULL && here == there && dlclose(other) == 0 && here->value() == 0);
    other = dlopen("other.py", RTLD_NOW);
    there = dlsym(other, "shared");
    CHECK(dlclose(app) == 0 && !linkpy_is_handle(app) && there->value() == 0 && there->add(0) == 0);
    CHECK(dlclose(other) == 0 && !linkpy_is_handle(there));
    app = dlopen("app.py", RTLD_NOW);
    return app == NULL;
}

static void close_app(void *closed)
{
    *(int *) closed = dlclose(app) == 0;
}

/* Python code that runs while a struct is made closes the module. */
static int closed_meanwhile(void)
{
    int closed = 0;
    ((set_hook *) dlsym(app, "hook_adds"))((struct hook) {close_app, &closed});
    CHECK(dlsym(app, "hooked") == NULL && closed && error_has("hooked: the handle was closed", ""));
    CHECK(!linkpy_is_handle(app));
    app = dlopen("app.py", RTLD_NOW);
    return app == NULL;
}

static void *count(void *counter)
{
    for (int i = 0; i < 1000; i++)
        ((struct counter *) counter)->add(1);
    return NULL;
}

static int again(void)
{
    new_counter *make = dlsym(app, "make"), *same = dlsym(app, "same");
    struct counter *c = make(0);
    pthread_t thread[2];
    for (int i = 0; i < 2; i++)
        CHECK(pthread_create(&thread[i], NULL, count, c) == 0);
    for (int i = 0; i < 2; i++)
        CHECK(pthread_join(thread[i], NULL) == 0);
    CHECK(c->value() == 2000);
    linkpy_release(c);

    const int before = references(), objects = living();
    for (int i = 0; i < 1000; i++)
    {
        struct counter *shared = same(0), *own = make(i);
        CHECK(shared->value() == 0 && own->add(1) == i + 1);
        linkpy_release(shared);
        linkpy_release(own);
        CHECK(((new_counter *) dlsym(app, "make_incomplete"))(1) == NULL && dlerror() != NULL);
    }
    CHECK(references() == before && living() == objects);
    return 0;
}

int main(void)
{
    app = dlopen("app.py", RTLD_NOW);
    if (app == NULL)
        printf("%s\n", dlerror());
    CHECK(app != NULL);
    if (shared() || closed_meanwhile())
        return 1;
    a_counter = dlsym(app, "is_counter");
    the_add = dlsym(app, "is_add");
    living = dlsym(app, "alive");
    references = dlsym(app, "refs");
    CHECK(a_counter != NULL && the_add != NULL && living != NULL && references != NULL);
    if (results() || names() || again())
        return 1;
    CHECK(dlclose(app) == 0 && dlerror() == NULL);
    printf("method_structs: ok\n");
    return 0;
}
