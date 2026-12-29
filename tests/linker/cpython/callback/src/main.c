#include <stdio.h>
#include <string.h>
#include "calls.py.h"

/* What the last function called from Python was given. */
static char seen[1024];
static size_t used;
static int calls;

#define SEE(...) (used += snprintf(seen + used, sizeof seen - used, __VA_ARGS__))

static void begin(const char *name, void *self)
{
    used = 0;
    SEE("%d %s(%s)", ++calls, name, (const char *) self);
}

static void see_bytes(const char *name, const void *data, size_t len)
{
    SEE(" %s=", name);
    for (size_t i = 0; i < len; i++)
        SEE("%02x", ((const unsigned char *) data)[i]);
}

static void see_headers(struct wsgi_headers headers)
{
    SEE(" headers=%zu", headers.len);
    for (size_t i = 0; i < headers.len; i++)
    {
        see_bytes("name", headers.items[i].name.data, headers.items[i].name.len);
        see_bytes("value", headers.items[i].value.data, headers.items[i].value.len);
    }
}

static int every_fn(void *self, int i, unsigned char small, double d, _Bool b, const char *s,
                    struct wsgi_bytes bytes, struct wsgi_str latin, struct wsgi_headers headers,
                    struct point p, linkpy_object last)
{
    begin("every", self);
    SEE(" i=%d small=%d d=%g b=%d", i, small, d, b);
    if (s != NULL)
        see_bytes("s", s, strlen(s));
    see_bytes("bytes", bytes.data, bytes.len);
    see_bytes("latin", latin.data, latin.len);
    see_headers(headers);
    SEE(" p=%d,%g last=%d", p.x, p.y, last != NULL);
    return -i;
}

static enum color more_fn(void *self, enum color c, float f, struct tiny_bytes bytes)
{
    begin("more", self);
    SEE(" c=%d f=%g len=%d", c, f, bytes.len);
    return c == RED ? BLUE : RED;
}

static long tree_fn(void *self, struct node node)
{
    long sum = node.value;
    for (int i = 0; i < node.children.len; i++)
        sum += tree_fn(self, node.children.items[i]);
    return sum;
}

static struct record lookup_fn(const void *self, struct option option, struct choice choice)
{
    struct record r = {"abcde", {1, 2, 3, 4, 5, 6, 7, 255}, BLUE, 7};
    begin("lookup", (void *) self);
    SEE(" option=%s,%d choice=%s,%d", option.name, option.color, choice.name, choice.on);
    return r;
}

static struct point results_fn(void *self, int which)
{
    struct point p = {which, 0.5};
    (void) self;
    if (which < 0)
        linkpy_raise("refused");
    if (which == 100)
        p.x = later(2);
    if (which == 101)
    {
        linkpy_raise("first");
        linkpy_raise("second");
    }
    return p;
}

static const char *texts_fn(void *self, int which)
{
    (void) self;
    return which == 0 ? seen : which == 1 ? NULL : "\xff";
}

static void write_fn(void *self, struct wsgi_bytes data)
{
    begin("write", self);
    see_bytes("data", data.data, data.len);
}

static struct wsgi_write start_fn(void *self, struct wsgi_str status, struct wsgi_headers headers,
                                  linkpy_object exc_info)
{
    struct wsgi_write write = {status.len == 0 ? NULL : write_fn, self};
    begin("start", self);
    see_bytes("status", status.data, status.len);
    see_headers(headers);
    SEE(" exc_info=%d", exc_info != NULL);
    return write;
}

int main(void)
{
    char one[] = "one", two[] = "two";
    int failed = 0, held;

    for (int which = 0; ; which++)
    {
        char *self = which % 2 ? two : one;
        held = run(which, (struct every) {every_fn, self}, (struct more) {more_fn, self},
                   (struct tree) {tree_fn, self}, (struct lookup) {lookup_fn, self},
                   (struct results) {results_fn, self}, (struct texts) {texts_fn, self},
                   (struct wsgi_start_response) {start_fn, self});
        if (held < 0)
            break;
        failed += !held;
    }
    for (int which = 0; which < 2; which++)
        if (!later(which))
        {
            printf("later(%d) failed\n", which);
            failed++;
        }
    linkpy_raise("nobody to raise it for");
    if (failed == 0)
        printf("callback: ok\n");
    return failed != 0;
}
