#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "linkpy.h"
#include "mytest.py.h"

#define CHECK(cond) \
    do { if (!(cond)) { printf("main.c:%d: %s\n", __LINE__, #cond); return 1; } } while (0)
/* The result slot starts out dirty. */
#define GET(r, call) (memset(&(r), 0xAA, sizeof (r)), (r) = (call))

static int only_int_set(const struct value *v)
{
    struct value want;
    memset(&want, 0, sizeof want);
    want.kind = V_INT;
    want.u.i = 7;
    return memcmp(v, &want, sizeof want) == 0;
}

static void not_linkpys(void) {}

int main(void)
{
    struct value v;
    tiny t;

    GET(v, get(0));
    CHECK(v.kind == V_BYTES && v.u.bytes.len == 3 && memcmp(v.u.bytes.data, "a\0b", 3) == 0);
    free(v.u.bytes.data);
    GET(v, get(1));
    CHECK(v.kind == V_BYTES && v.u.bytes.len == 0 && v.u.bytes.data != NULL);
    free(v.u.bytes.data);
    GET(v, get(2));
    CHECK(only_int_set(&v));
    GET(v, get(3));
    CHECK(v.kind == V_FLOAT && v.u.d == 2.5);
    GET(v, get(4));
    CHECK(v.kind == V_BOOL && v.u.b);
    GET(v, get(5));
    CHECK(v.kind == V_NONE);

    /* No arm for a str, an int too big for the arm, an exception, sys.exit(). */
    static const int bad[] = {6, 7, 100, 101};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
    {
        GET(v, get(bad[i]));
        CHECK(v.kind == V_ERROR);
        GET(v, get(2));
        CHECK(only_int_set(&v));
    }

    GET(t, get_tiny(9));
    CHECK(t.kind == T_BYTES && t.b.len == 3 && memcmp(t.b.data, "xyz", 3) == 0);
    free(t.b.data);
    GET(t, get_tiny(8));    /* 300 bytes, an unsigned char length */
    CHECK(t.kind == T_ERROR);
    GET(t, get_tiny(5));    /* None, and no tag for it */
    CHECK(t.kind == T_ERROR);

    struct narrow n;
    GET(n, get_narrow(0));
    CHECK(n.kind == class && n.u.c == 65);
    GET(n, get_narrow(1));
    CHECK(n.kind == new && n.u.f == 1.5f);
    GET(n, get_narrow(2));  /* 1e300, a float */
    CHECK(n.kind == 0);
    GET(n, get_narrow(3));
    CHECK(n.kind == new && n.u.f > 1e38f);
    GET(n, get_narrow(4));
    CHECK(n.kind == 0);

    struct own o = get_own();
    CHECK(o.kind == O_BYTES && o.u.bytes.len == 9 && (unsigned long) o.u.bytes.data == own_address());
    linkpy_release(o.u.bytes.data);

    /* There, though nothing here returns a function pointer. */
    linkpy_release(NULL);
    linkpy_release(not_linkpys);

    GET(v, get(102));       /* removes gone() */
    CHECK(v.kind == V_NONE);
    GET(v, gone(0));
    CHECK(v.kind == V_ERROR);

    printf("tagged_return: ok\n");
    return 0;
}
