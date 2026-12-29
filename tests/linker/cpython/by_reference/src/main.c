#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)
#define TEXT(s) ((linkpy_str) {(s), sizeof(s) - 1})

static void *app;
static struct reply (*nested)(struct point *p);
static struct point *inner_point;
static void *volatile overwritten;

static long add_self(void *self, long n) { return *(long *) self + n; }
static linkpy_str name_of(void *self)
{
    char *name = malloc(2);
    (void) self;
    memcpy(name, "in", 2);
    return (linkpy_str) {name, 2};
}
static long call_python(void *self, long n)
{
    (void) self;
    inner_point->x = (int) n;
    return nested(inner_point).kind == FAILED ? -1 : inner_point->x;
}

static struct environ *make_environ(struct point *p, linkpy_object object)
{
    static long self = 37, more = 100;
    struct environ *e = malloc(sizeof *e);
    struct item *items = malloc(8 * sizeof *items);
    items[0] = (struct item) {TEXT("text"), {V_TEXT, {.text = TEXT("caf\xe9")}}};
    items[1] = (struct item) {TEXT("number"), {V_NUMBER, {.number = -5}}};
    items[2] = (struct item) {TEXT("version"), {V_VERSION, {.version = {3, TEXT("x")}}}};
    items[3] = (struct item) {TEXT("object"), {V_OBJECT, {.object = object}}};
    items[4] = (struct item) {TEXT("call"), {V_CALL, {.call = {add_self, &self}}}};
    items[5] = (struct item) {TEXT("input"), {V_INPUT, {.input = {name_of, add_self, &more}}}};
    items[6] = (struct item) {TEXT("point"), {V_POINT, {.point = p}}};
    items[7] = (struct item) {TEXT("none"), {V_NONE, {0}}};
    e->items = items;
    e->len = 8;
    return e;
}

static struct point *make_point(int x)
{
    struct point *p = calloc(1, sizeof *p);
    p->x = x;
    return p;
}

static int structs(void)
{
    thing *get_thing = linkpy_cast(dlsym(app, "thing"), thing);
    linkpy_object object = get_thing();
    struct point *p = make_point(1), *other = make_point(3);
    struct environ *e = make_environ(p, object);
    show *f = linkpy_cast(dlsym(app, "show"), show);
    blocks *count = linkpy_cast(dlsym(app, "blocks"), blocks);
    long before = 0;
    for (int i = 0; i < 1100; i++) {
        if (i == 100)
            before = count();
        struct reply r = f(e, other);
        CHECK(r.kind == NUMBER && r.u.number == 1);
        CHECK(p->x == 2 && other->y == 0.5 && e->len == 8);
        p->x = 1;
    }
    CHECK(count() < before + 50);
    linkpy_release(object);
    linkpy_release(f);
    return 0;
}

static int members(void)
{
    static const unsigned char body[] = {0, 1, 2};
    struct point *next = make_point(10), *p = make_point(1);
    *p = (struct point) {.x = 1, .y = 2.5, .f = 0.25f, .small = 200, .c = 'A', .on = 1, .big = -1UL, .name = "ab", .label = "\xc5\x91",
                         .color = GREEN, .in = {-1, 1L << 40}, .next = next, .body = body, .len = 3, .count = 3};
    p->inners = calloc(3, sizeof *p->inners);
    for (int i = 0; i < 3; i++)
        p->inners[i].b = i;
    read_point *f = linkpy_cast(dlsym(app, "read_point"), read_point);
    struct reply r = f(p);
    CHECK(r.kind == NUMBER && r.u.number == 5);
    CHECK(p->x == 5 && p->small == 6 && !p->on && p->in.a == 7 && p->inners[1].b == 8 && next->x == 10);
    return 0;
}

static int arguments(void)
{
    struct inner *inners = calloc(2, sizeof *inners);
    inners[1].b = 1;
    pairs *f = linkpy_cast(dlsym(app, "pairs"), pairs);
    CHECK(f(1, (const unsigned char *) "a\0b", 3, inners, 2, 2).u.number == 5);
    CHECK(f(1, NULL, 0, inners, 1, 2).u.number == 1);
    CHECK(f(1, NULL, 3, inners, 1, 2).kind == FAILED);

    struct value *v = malloc(sizeof *v);
    one_value *g = linkpy_cast(dlsym(app, "one_value"), one_value);
    *v = (struct value) {V_NUMBER, {.number = 12}};
    CHECK(g(v).u.number == 12);
    *v = (struct value) {V_POINT, {.point = make_point(13)}};
    CHECK(g(v).u.number == 13);
    v->kind = V_NONE;
    CHECK(g(v).kind == NUMBER && g(NULL).kind == NUMBER);
    v->kind = V_ERROR;
    CHECK(g(v).kind == FAILED);

    struct point *p = make_point(1);
    change *c = linkpy_cast(dlsym(app, "change"), change);
    plain *l = linkpy_cast(dlsym(app, "plain"), plain);
    c(p);
    CHECK(p->x == 2 && l(p) == 2 && l(NULL) == 0);
    struct function made = linkpy_cast(dlsym(app, "make"), make)();
    CHECK(made.kind == FUNCTION && made.u.fn(p, (const unsigned char *) "1234", 4).u.number == 4 && p->x == 4);
    linkpy_release(made.u.fn);
    return 0;
}

/* A call that fails, and one from Python to C to Python: each lends for itself. */
static int calls(void)
{
    struct point *p = make_point(1);
    nested = linkpy_cast(dlsym(app, "fails"), read_point);
    CHECK(nested(p).kind == FAILED && p->x == 99);
    thing *get_thing = linkpy_cast(dlsym(app, "thing"), thing);
    linkpy_object object = get_thing();
    struct environ *e = make_environ(p, object);
    ((struct item *) e->items)[4].value.u.call.fn = call_python;
    inner_point = make_point(0);
    nested = linkpy_cast(dlsym(app, "one_point"), read_point);
    p->x = 6;
    struct reply r = linkpy_cast(dlsym(app, "outer"), show)(e, p);
    CHECK(r.kind == NUMBER && r.u.number == 6 && inner_point->x == 7);
    /* Python kept the environ and the point: their memory lives on. */
    free((void *) e->items);
    free(e);
    free(p);
    for (int i = 0; i < 100; i++) {
        overwritten = memset(malloc(sizeof *p), 0x5a, sizeof *p);
        overwritten = memset(malloc(8 * sizeof(struct item)), 0x5a, 8 * sizeof(struct item));
    }
    CHECK(linkpy_cast(dlsym(app, "after"), after)().kind == NUMBER);
    return 0;
}

int main(void)
{
    app = dlopen("app.py", RTLD_NOW);
    CHECK(app != NULL);
    if (getenv("BY_REFERENCE_FAILS") != NULL) {
        CHECK(linkpy_cast(dlsym(app, "read_point"), read_point)(make_point(1)).kind == FAILED);
        return 0;
    }
    if (structs() || members() || arguments() || calls())
        return 1;
    printf("by_reference: ok\n");
    return 0;
}
