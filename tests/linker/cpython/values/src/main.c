#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "values.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)
#define TEXT(s) ((struct text) {s, sizeof(s) - 1})
#define LEN(a) (sizeof(a) / sizeof *(a))

static int says(struct reply r, const char *want)
{
    if (r.kind == REPLY_ERROR)
        return want == NULL;
    int same = want != NULL && r.u.bytes.len == strlen(want) && memcmp(r.u.bytes.data, want, r.u.bytes.len) == 0;
    if (!same)
        printf("got %.*s\n", (int) r.u.bytes.len, r.u.bytes.data);
    free(r.u.bytes.data);
    return same;
}

static const struct entry ab[] = {
    {{"a", 1}, {VALUE_INT, {.i = 1}}},
    {{"b", 1}, {VALUE_NONE, {.i = 0}}},
};

static struct value make(void *self, int which)
{
    (void) self;
    if (which == -1)
        linkpy_raise("said so");
    struct value v = {which == -1 ? 9 : which, {.l = 7}};
    if (which == VALUE_TEXT)
        v.u.text = TEXT("\xe9");
    if (which == VALUE_TABLE)
        v.u.table = (struct table) {ab, LEN(ab)};
    return v;
}

static struct text text(void *self, int which)
{
    static char lent[] = "lent";
    (void) self;
    return which == 0 ? (struct text) {lent, 4} : (struct text) {NULL, 0};
}

static struct given give(void *self, int which)
{
    struct given g = {NULL, 1};
    (void) self;
    if (which >= 0)
    {
        g.data = malloc(which + 1);
        g.len = which;
        memset(g.data, 'x', which);
    }
    return g;
}

/* -1: a large item, then one that cannot be converted. */
static struct given_list list(void *self, int which)
{
    struct given_list l = {malloc(2 * sizeof(struct given)), 2};
    (void) which;
    l.items[0] = give(self, which < 0 ? 65536 : 1);
    l.items[1] = give(self, which < 0 ? -1 : 2);
    return l;
}

static struct given_points point(void *self, int which)
{
    struct given_points p = {malloc(which * sizeof(struct point)), which};
    (void) self;
    for (int i = 0; i < which; i++)
        p.items[i] = (struct point) {i, i};
    return p;
}

static int twice(void *self, int x) { return *(int *) self * x; }
static int up(void *self) { return ++*(int *) self; }
static int down(void *self) { return --*(int *) self; }

static struct lent_points lend(void *self, int which)
{
    static fixed_point points[] = {{1, 2}, {3, 4}};
    (void) self;
    return (struct lent_points) {points, which};
}

static linkpy_object keep(void *self, linkpy_object object)
{
    if (!note(object, object))
        linkpy_raise("not the same");
    return self == NULL ? object : NULL;
}

int main(void)
{
    CHECK(says(show_text(TEXT("\xe9t\0x")), "'\303\251t\\x00x'"));
    CHECK(says(show_text((struct text) {NULL, 0}), "''"));
    CHECK(says(show_text((struct text) {NULL, 1}), NULL));
    CHECK(says(show_bytes((struct bytes) {(const unsigned char *) "\xff\0", 2}, (struct counted) {"s", 3}),
               "(b'\\xff\\x00', namespace(s='s', n=3))"));
    CHECK(says(show_bytes((struct bytes) {(const unsigned char *) "", -1}, (struct counted) {"s", 3}), NULL));

    const struct point p[] = {{1, 2}, {3, 4}, {5, 6}};
    const struct shape s[] = {{TEXT("one"), {p, 1}}, {TEXT("none"), {NULL, 0}}, {TEXT("two"), {p + 1, 2}}};
    CHECK(says(show_shapes((struct shapes) {s, 0}), "[]"));
    CHECK(says(show_shapes((struct shapes) {s, 1}), "[namespace(name='one', points=[namespace(x=1, y=2)])]"));
    CHECK(says(show_shapes((struct shapes) {s + 1, 2}),
               "[namespace(name='none', points=[]), namespace(name='two', points=[namespace(x=3, y=4), namespace(x=5, y=6)])]"));

    const struct score scores[] = {{3, 0.5}, {1, 1.5}, {3, 2.5}};
    CHECK(says(show_scores((struct scores) {scores, 3}), "{3: 2.5, 1: 1.5}"));
    CHECK(says(show_scores((struct scores) {NULL, 0}), "{}"));
    const struct odd odds[] = {{{p, 1}, 1}};
    CHECK(says(show_odds((struct odds) {odds, 1}), NULL));

    CHECK(says(show_value((struct value) {VALUE_LONG, {.l = -5}}), "-5"));
    CHECK(says(show_value((struct value) {VALUE_NONE, {.l = 0}}), "None"));
    CHECK(says(show_value((struct value) {VALUE_ERROR, {.l = 0}}), NULL));
    CHECK(says(show_value((struct value) {9, {.l = 0}}), NULL));

    struct entry t[] = {ab[0], ab[1], {TEXT("t"), {VALUE_TABLE, {.table = {ab, 1}}}}, {TEXT("e"), {VALUE_ERROR, {.i = 0}}}};
    CHECK(says(show_table((struct table) {t, 3}), "{'a': 1, 'b': None, 't': {'a': 1}}"));
    CHECK(says(show_table((struct table) {t, 4}), NULL));
    CHECK(says(change_table((struct table) {t, 2}), "{'b': None, 'new': 1}"));
    CHECK(says(show_table((struct table) {t, 2}), "{'a': 1, 'b': None}"));

    int two = 2;
    struct inner in = {{scores, 1}, BLUE, LARGE, {"abc", {(const unsigned char *) "x", 1}}};
    CHECK(says(show_inner(in, SMALL),
               "(namespace(scores={3: 0.5}, color=1, size=2, rest=namespace(name=b'abc\\x00', data=b'x')), 1)"));
    CHECK(says(use_any((any) {ANY_NAME, {.name = "abc"}}), "b'abc\\x00'"));
    CHECK(says(use_any((any) {ANY_SIZE, {.size = LARGE}}), "2"));
    CHECK(says(use_any((any) {ANY_CALL, {.call = {twice, &two}}}), "40"));
    CHECK(says(use_methods((struct methods) {{up, down, &two}, 5}), "(3, 2, 5)"));
    CHECK(lent((struct lender) {lend, NULL}));

    struct shower shower = get_shower();
    CHECK(shower.kind == SHOWER_FN);
    CHECK(says(shower.u.show((struct table) {t, 2}, (struct points) {p, 1}), "({'a': 1, 'b': None}, [namespace(x=1, y=2)])"));
    CHECK(says(shower.u.show((struct table) {t, 4}, (struct points) {p, 1}), NULL));
    linkpy_release(shower.u.show);

    static struct entry large[1000];
    for (size_t i = 0; i < LEN(large); i++)
        large[i] = (struct entry) {TEXT("long enough a key"), {VALUE_TEXT, {.text = TEXT("and a value")}}};
    large[500].value.kind = VALUE_ERROR;
    show_table((struct table) {large, LEN(large)});
    const long before = blocks();
    for (int i = 0; i < 100; i++)
        CHECK(says(show_table((struct table) {large, LEN(large)}), NULL));
    CHECK(blocks() - before < 50);

    const struct giver giver = {give, NULL};
    const struct lister lister = {list, NULL};
    CHECK(results((struct maker) {make, NULL}, (struct texter) {text, NULL}, giver, lister, (struct pointer) {point, NULL}));
    CHECK(many(giver, lister));
    const size_t used = mallinfo2().uordblks;
    CHECK(many(giver, lister));
    CHECK(mallinfo2().uordblks < used + (1 << 20));

    const struct pair pairs[] = {{1, "one"}, {2, NULL}};
    CHECK(says(show_tuples(pairs[0], (struct single) {0.5}, (struct pairs) {pairs, 2}, (struct either) {EITHER_PAIR, {{3, 1}}}),
               "((1, 'one'), (0.5,), [(1, 'one'), (2, None)], (3, True))"));
    CHECK(says(show_namespaces((struct gap) {1, 2}, (struct swapped) {1, 2}), "(namespace(_0=1, _2=2), namespace(_1=1, _0=2))"));
    const struct sizes swapped = swap((struct sizes) {1, 1L << 20});
    CHECK(swapped._0 == 1 << 20 && swapped._1 == 1);
    CHECK(keeps((struct keeper) {keep, NULL}));
    printf("values: ok\n");
    return 0;
}
