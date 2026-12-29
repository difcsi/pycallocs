#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lent.py.h"

static int failed;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); failed = 1; } } while (0)

static struct body last;
static void at_end(void)
{
    linkpy_release(last.u.bytes.data);
}

int main(void)
{
    const int before = references();

    struct body b = body(0);
    CHECK(b.kind == BODY_BYTES && b.u.bytes.len == 2048 && (unsigned long) b.u.bytes.data == address());
    CHECK(references() == before + 1);
    linkpy_release(b.u.bytes.data);
    CHECK(references() == before);

    struct copy c = copy();
    CHECK(c.kind == COPY_BYTES && c.u.bytes.len == 2048 && (unsigned long) c.u.bytes.data != address());
    CHECK(references() == before && memcmp(c.u.bytes.data, (void *) address(), 2048) == 0);
    free(c.u.bytes.data);

    /* The same object twice is given back twice. */
    b = body(1);
    CHECK(b.kind == BODY_ITER);
    struct chunk one = b.u.next(), two = b.u.next(), none = b.u.next(), end = b.u.next();
    CHECK(one.kind == CHUNK_DATA && one.u.data.data == two.u.data.data && one.u.data.len == 2048);
    CHECK(none.kind == CHUNK_DATA && none.u.data.len == 0 && end.u.data.len == 3 && memcmp(end.u.data.data, "end", 4) == 0);
    CHECK(b.u.next().kind == CHUNK_END);
    linkpy_release(b.u.next);
    CHECK(references() == before + 1);
    linkpy_release(one.u.data.data);
    CHECK(references() == before + 1);
    linkpy_release(two.u.data.data);
    linkpy_release(none.u.data.data);
    linkpy_release(end.u.data.data);
    CHECK(references() == before);

    b = body(3);
    CHECK(b.kind == BODY_BYTES && b.u.bytes.len == 10 && memcmp(b.u.bytes.data, "a subclass", 11) == 0);
    linkpy_release(b.u.bytes.data);
    CHECK(body(4).kind == BODY_ERROR);

    /* C has the only reference. */
    b = body(0);
    drop();
    CHECK(b.u.bytes.data[255] == 255 && b.u.bytes.data[2047] == 255);
    linkpy_release(b.u.bytes.data);

    for (int i = 0; i < 100; i++)
        linkpy_release(body(2).u.bytes.data);
    struct mallinfo2 start = mallinfo2();
    for (int i = 0; i < 1000; i++)
        linkpy_release(body(2).u.bytes.data);
    struct mallinfo2 stop = mallinfo2();
    CHECK(stop.uordblks + stop.hblkhd < start.uordblks + start.hblkhd + 100000);

    /* Not from LinkPy, or no longer: a message, and nothing else. */
    linkpy_release(b.u.bytes.data);

    last = body(2);
    atexit(at_end);
    if (!failed) puts("lent bytes: ok");
    return failed;
}
