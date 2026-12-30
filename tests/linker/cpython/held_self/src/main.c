#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../memory.h"
#include "app.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)

struct state { long n; char rest[1000]; };
static void *volatile overwritten;

static long ask_state(void *self) { return self == NULL ? -1 : ((struct state *) self)->n; }
static long add_state(void *self, long n) { return ((struct state *) self)->n += n; }

static struct state *make_state(void)
{
    struct state *s = malloc(sizeof *s);
    memset(s, 0, sizeof *s);
    s->n = 5;
    return s;
}
static void overwrite(void)
{
    for (int i = 0; i < 20; i++) {
        overwritten = memset(malloc(sizeof(struct state)), 0x5a, sizeof(struct state));
        free(overwritten);
    }
}
#define THREE(s) (struct ask) {ask_state, (s)}, (struct add) {add_state, (s)}, (struct both) {ask_state, add_state, (s)}

/* Every second of many blocks, so that Alaska moves them together. */
static int many(void)
{
    enum { COUNT = 2000 };
    static struct state *states[COUNT];
    void *app = dlopen("app.py", RTLD_LAZY);
    keep_more *keep = linkpy_cast(dlsym(app, "keep_more"), keep_more);
    ask_all *all = linkpy_cast(dlsym(app, "ask_all"), ask_all);
    CHECK(keep != NULL && all != NULL);
    for (int i = 0; i < COUNT; i++) {
        states[i] = make_state();
        states[i]->n = i;
    }
    for (int i = 0; i < COUNT; i++) {
        if (i % 2 == 0)
            CHECK(keep((struct ask) {ask_state, states[i]}, (struct named) {{"n", 1}, {add_state, states[i]}}).u.number == i / 2 + 1);
        free(states[i]);
        states[i] = NULL;
    }
    CHECK(all().u.number == COUNT / 2);
    linkpy_release(keep);
    linkpy_release(all);
    CHECK(dlclose(app) == 0);
    return 0;
}

int main(void)
{
    if (getenv("HELD_SELF_FAILS") != NULL) {
        CHECK(drops((struct ask) {ask_state, make_state()}).kind == FAILED);
        return 0;
    }
    size_t before = 0;
    for (int i = 0; i < WARM_UP + 1000; i++) {
        round_of(i);
        if (i == WARM_UP)
            before = memory_in_use();
        const int which = 1 + i % 7, count = (which & 1) + (which >> 1 & 1) + (which >> 2);
        struct state *s = make_state();
        CHECK(keep(THREE(s), which).u.number == count);
        CHECK(s->n == 5);
        free(s);
        overwrite();
        CHECK(kept().u.number == 5 * count);
        CHECK(drop(i % 2).kind == NUMBER);

        /* Python lets go first: the state is C's. */
        s = make_state();
        CHECK(drops((struct ask) {ask_state, s}).u.number == 5);
        overwrite();
        CHECK(s->n == 5);
        free(s);
    }
    CHECK(memory_in_use() < before + GROWTH);
    CHECK(many() == 0);

    struct state *s = make_state();
    CHECK(same((struct both) {ask_state, add_state, s}, (struct both) {ask_state, add_state, s}).u.number == 1);
    free(s);
    CHECK(drops((struct ask) {ask_state, NULL}).u.number == -1);
    static struct state fixed = {.n = 7};
    CHECK(drops((struct ask) {ask_state, &fixed}).kind == FAILED);
    printf("held_self: ok\n");
    return 0;
}
