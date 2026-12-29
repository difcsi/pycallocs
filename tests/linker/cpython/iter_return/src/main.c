#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "streams.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)

static int gives(next_fn next, const char *want)
{
    struct chunk c;
    memset(&c, 0xAA, sizeof c);
    c = next();
    if (c.kind != CHUNK_DATA)
        return 0;
    int same = c.u.data.len == strlen(want) && memcmp(c.u.data.data, want, c.u.data.len) == 0;
    free(c.u.data.data);
    return same;
}
static int ends(next_fn next) { return next().kind == CHUNK_END; }
static int fails(next_fn next) { return next().kind == CHUNK_ERROR; }

static next_fn open_next(int which)
{
    struct stream s;
    memset(&s, 0xAA, sizeof s);
    s = open_stream(which);
    return s.kind == STREAM_ITER ? s.u.next : NULL;
}

static struct chunk not_linkpys(void)
{
    struct chunk c = {CHUNK_END, {{NULL, 0}}};
    return c;
}

static next_fn left_open;
static void at_exit(void) { linkpy_release(left_open); }

int main(void)
{
    next_fn next, other;

    CHECK((next = open_next(0)) != NULL);
    CHECK(gives(next, "a") && gives(next, "") && gives(next, "bc") && ends(next) && ends(next));
    linkpy_release(next);

    CHECK((next = open_next(1)) != NULL);
    CHECK(gives(next, "x") && closed(1) == 0);
    linkpy_release(next);
    CHECK(closed(1) == 1);

    CHECK((next = open_next(2)) != NULL);
    CHECK(gives(next, "one") && gives(next, "two") && ends(next) && closed(2) == 0);
    linkpy_release(next);
    CHECK(closed(2) == 1);

    CHECK((next = open_next(3)) != NULL);
    CHECK(fails(next) && ends(next));
    linkpy_release(next);
    for (int which = 4; which <= 5; which++)
    {
        CHECK((next = open_next(which)) != NULL);
        CHECK(gives(next, "x") && fails(next) && ends(next));
        linkpy_release(next);
        CHECK(closed(which) == 1);
    }

    CHECK((next = open_next(6)) != NULL);
    CHECK(fails(next) && gives(next, "b") && ends(next));
    linkpy_release(next);
    CHECK((next = open_next(8)) != NULL);
    CHECK(gives(next, "a") && ends(next) && ends(next));
    linkpy_release(next);

    /* Two at once, one of them with a None item. */
    CHECK((next = open_next(0)) != NULL && (other = open_next(7)) != NULL && next != other);
    CHECK(gives(next, "a") && gives(other, "a") && gives(next, "") && fails(other));
    CHECK(gives(next, "bc") && gives(other, "b") && ends(next) && ends(other));
    linkpy_release(other);
    CHECK(ends(next));
    linkpy_release(next);

    for (int which = 13; which <= 14; which++)
        CHECK(open_stream(which).kind == STREAM_ERROR && closed(which) == 1);

    struct stream s = open_stream(9);
    CHECK(s.kind == STREAM_BYTES && s.u.body.len == 5 && memcmp(s.u.body.data, "plain", 5) == 0);
    free(s.u.body.data);

    CHECK((next = open_next(10)) != NULL);
    struct chunk big = next();
    CHECK(big.kind == CHUNK_DATA && big.u.data.len == 1 << 20);
    for (size_t i = 0; i < big.u.data.len; i++)
        CHECK(big.u.data.data[i] == 0);
    free(big.u.data.data);
    linkpy_release(next);

    CHECK((next = open_next(11)) != NULL);
    linkpy_release(next);
    linkpy_release((next_fn) NULL);
    linkpy_release(not_linkpys);

    struct op op = get_op(0);
    CHECK(op.kind == OP_FN && op.u.fn(7, 2) == 5 && op.u.fn(2, 7) == -5);
    linkpy_release(op.u.fn);
    CHECK(get_op(1).kind == OP_ERROR);

    struct half half = get_half(0);
    CHECK(half.kind == HALF_FN);
    CHECK(half.u.fn(-5, 2.0).kind == N_VALUE && half.u.fn(-5, 2.0).u.value == -2.5);
    CHECK(half.u.fn(1, 0.0).kind == N_ERROR);
    linkpy_release(half.u.fn);

    struct painter painter = get_painter(0);
    CHECK(painter.kind == P_FN && painter.u.fn(RED, NULL) == BLUE && painter.u.fn(BLUE, NULL) == RED);
    linkpy_release(painter.u.fn);

    static next_fn seen[1000];
    int distinct = 0;
    const int before = refs();
    for (int i = 0; i < 1000; i++)
    {
        CHECK((next = open_next(12)) != NULL && gives(next, "a"));
        int j = 0;
        while (j < distinct && seen[j] != next)
            j++;
        if (j == distinct)
            seen[distinct++] = next;
        linkpy_release(next);
    }
    CHECK(distinct < 100);
    CHECK(refs() == before);

    CHECK((left_open = open_next(1)) != NULL && gives(left_open, "x"));
    atexit(at_exit);
    printf("iter_return: ok\n");
    return 0;
}
