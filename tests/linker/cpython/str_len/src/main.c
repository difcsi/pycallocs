#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lengths.py.h"

static int failed;
static void is(const char *what, struct reply r, const char *expected)
{
    size_t n = strlen(expected);
    int ok = r.kind == REPLY_BYTES && r.u.bytes.len == n && memcmp(r.u.bytes.data, expected, n) == 0;
    if (!ok) { printf("%s: %.*s\n   not: %s\n", what, r.kind == REPLY_BYTES ? (int) r.u.bytes.len : 5, r.kind == REPLY_BYTES ? (char *) r.u.bytes.data : "error", expected); failed = 1; }
    if (r.kind == REPLY_BYTES) free(r.u.bytes.data);
}
#define STR(s) { s, sizeof(s) - 1 }

static char written[64];
static void do_write(void *self, const unsigned char *data, linkpy_len len)
{
    ++*(int *) self;
    snprintf(written + strlen(written), sizeof written - strlen(written), "[%.*s:%zu]", (int) len, data, len);
}
static char joined[64];
static linkpy_str do_join(void *self, const linkpy_latin1 *a, linkpy_len a_len, int n, const linkpy_latin1 *b, linkpy_len b_len)
{
    (void) self;
    char *p = joined;
    memcpy(p, a, a_len); p += a_len;
    while (n-- > 0) { memcpy(p, b, b_len); p += b_len; }
    linkpy_str s = { joined, (size_t) (p - joined) };
    return s;
}
static int do_add(void *self, const struct point *points, linkpy_len len, const int *more)
{
    (void) self;
    int sum = more != NULL ? *more : 100;
    for (size_t i = 0; i < len; i++) sum += points[i].x * points[i].y;
    return sum;
}
static double do_take(void *self, struct line l)
{
    (void) self;
    double sum = l.number + l.weight + 10 * (double) l.text_len + (unsigned char) l.text[0];
    for (size_t i = 0; i < l.points_len; i++) sum += 1000 * l.points[i].y;
    return sum;
}
static struct line do_make(void *self, linkpy_str text)
{
    (void) self;
    static char kept[16];
    memcpy(kept, text.data, text.len);
    struct line l = { 9, kept, text.len, NULL, 0, 2.5 };
    return l;
}

int main(void)
{
    linkpy_str text = STR("caf\xe9"), empty = { NULL, 0 };
    is("show", show(text), "'caf\xe9'");
    is("empty", show(empty), "''");
    struct entry entries[] = { { STR("a"), STR("1") }, { STR("b"), STR("") } };
    struct table t = { entries, 2 };
    is("table", show_table(t), "{'a': '1', 'b': ''}");
    linkpy_str some[] = { STR("x"), STR("yz") };
    struct names n = { some, 2 };
    is("names", show_names(n), "['x', 'yz']");
    struct point points[] = { { 1, 2 }, { 3, 4 } };
    struct line l = { 7, "a line of text", 6, points, 2, 1.5 };
    is("line", show_line(l), "7, 'a line', [(1, 2), (3, 4)], 1.5, ['number', 'points', 'text', 'weight']");

    int writes = 0;
    struct sink s = { do_write, &writes };
    struct joiner j = { do_join, NULL };
    struct adder a = { do_add, NULL };
    struct taker k = { do_take, NULL };
    struct maker m = { do_make, NULL };
    is("use", use(s, j, a, k, m), "[None, None, 'a\xe9\xe9', '', 114, 5, 6267.5, 268.0, (9, 'made', [], 2.5)]");
    if (writes != 2 || strcmp(written, "[some bytes:10][:0]") != 0) { printf("write: %d %s\n", writes, written); failed = 1; }
    is("misuse", misuse(s, j, a, k),
       "TypeError: sink() takes 1 argument (0 given)\n"
       "TypeError: sink() argument 1: expected bytes, not str\n"
       "TypeError: sink() takes 1 argument (2 given)\n"
       "TypeError: joiner() takes 3 arguments (2 given)\n"
       "TypeError: joiner() argument 3: expected str or bytes, not int\n"
       "UnicodeEncodeError: 'latin-1' codec can't encode character '\\u0111' in position 0: ordinal not in range(256)\n"
       "TypeError: adder() argument 1, item 0: expected a tuple of 2 items or an object with attribute 'x', not a tuple of 1\n"
       "TypeError: adder() argument 1: expected a list or tuple, not int\n"
       "TypeError: taker() argument 1: expected a tuple of 4 items or an object with attribute 'number', not a tuple of 3");
    if (!failed) puts("lengths: ok");
    return failed;
}
