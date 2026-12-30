#include "../../memory.h"
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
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
    for (int i = 0; i < 4000; i++) {
        if (i == 3000)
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

static int typed(void)
{
    read_point *f = dlsym(app, "typed_point");
    struct point *p = make_point(1);
    CHECK(f != NULL && f(p).u.number == 2 && f(p).u.number == 3 && p->x == 3);
    struct point_reader *methods = dlsym(app, "point_reader");
    CHECK(methods != NULL && methods->read(p).u.number == 13 && methods->read(p).u.number == 23 && p->x == 23);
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

static size_t block_size;
static void *last_block;
static int left;

static unsigned char *filled(size_t n)
{
    last_block = malloc(n);
    return memset(last_block, 'a', n);
}
static unsigned char *read_body(void *self, const long *size)
{
    (void) self;
    if (size != NULL && *size == -1)
        linkpy_raise("no");
    return size == NULL ? filled(block_size) : *size < 0 ? NULL : filled(*size);
}
static struct lines read_lines(void *self, long n)
{
    (void) self;
    struct lines lines = {malloc(n * sizeof(unsigned char *)), n};
    for (long i = 0; i < n; i++)
        lines.items[i] = filled(block_size);
    return lines;
}
static struct line next_line(void *self)
{
    (void) self;
    if (left == 3)
        return (struct line) {LAST_LINE, {0}};
    return (struct line) {LINE, {.line = filled(++left)}};
}
static const struct reader reader = {read_body, read_lines, next_line, NULL};

static long write_all(void *self, linkpy_str status, const unsigned char *data, linkpy_len len, const char *name)
{
    (void) self;
    long sum = status.len + (name != NULL ? strlen(name) : 0);
    if (status.len == 4 && memcmp(status.data, "caf\xe9", 4) != 0)
        return -1;
    for (size_t i = 0; i < len; i++)
        sum += data[i];
    return sum;
}

static int gives(void)
{
    static const struct writer writer = {write_all, NULL};
    bodies *f = linkpy_cast(dlsym(app, "bodies"), bodies);
    writes *w = linkpy_cast(dlsym(app, "writes"), writes);
    struct environ *e = make_environ(make_point(1), NULL);
    size_t before = 0;
    for (int i = 0; i < WARM_UP + 1000; i++) {
        round_of(i);
        if (i == WARM_UP)
            before = memory_in_use();
        block_size = i % 2 ? 60000 : 70000;
        left = 0;
        struct reply r = f(&reader);
        CHECK(r.kind == NUMBER && r.u.number == (long) block_size);
        CHECK(w(&reader, &writer, e).kind == NUMBER);
    }
    CHECK(memory_in_use() < before + GROWTH);
    return 0;
}

/* What came from C goes back: the same memory, until linkpy_release. */
static int given_back(void)
{
    echo *f = linkpy_cast(dlsym(app, "echo"), echo), *again = linkpy_cast(dlsym(app, "echo_again"), echo);
    echo *pieces = linkpy_cast(dlsym(app, "echo_pieces"), echo);
    echo_copy *copy = linkpy_cast(dlsym(app, "echo"), echo_copy);
    after *drop = linkpy_cast(dlsym(app, "drop"), after);
    size_t before = 0;
    for (int i = 0; i < WARM_UP + 1000; i++) {
        round_of(i);
        if (i == WARM_UP)
            before = memory_in_use();
        block_size = i % 2 ? 60000 : 70000;
        struct answer a = f(&reader);
        CHECK(a.kind == BODY && a.u.body.data == last_block && a.u.body.len == block_size);
        overwritten = memset(malloc(block_size), 'b', block_size);
        CHECK(a.u.body.data[0] == 'a' && a.u.body.data[block_size - 1] == 'a');
        free(overwritten);
        linkpy_release(a.u.body.data);

        struct copied c = copy(&reader);
        CHECK(c.kind == COPY && c.u.copy.data != last_block && c.u.copy.len == block_size && c.u.copy.data[9] == 'a');
        free(c.u.copy.data);

        CHECK(drop().kind == NUMBER);
        struct answer one = again(&reader), two = again(&reader);
        CHECK(one.kind == BODY && one.u.body.data == two.u.body.data && drop().kind == NUMBER);
        linkpy_release(one.u.body.data);
        overwritten = memset(malloc(block_size), 'b', block_size);
        CHECK(two.u.body.data[0] == 'a');
        free(overwritten);
        linkpy_release(two.u.body.data);

        struct answer p = pieces(&reader);
        struct piece piece;
        size_t all = 0;
        CHECK(p.kind == PIECES);
        while ((piece = p.u.next()).kind == PIECE) {
            all += piece.u.data.len;
            linkpy_release(piece.u.data.data);
        }
        CHECK(piece.kind == LAST_PIECE && all == 2 * block_size + 1);
        linkpy_release(p.u.next);
    }
    CHECK(memory_in_use() < before + GROWTH);
    CHECK(linkpy_cast(dlsym(app, "echo_wrong"), echo)(&reader).kind != BODY);
    return 0;
}

static int texts(void)
{
    struct environ *e = make_environ(make_point(1), NULL);
    char *text = malloc(4);
    memcpy(text, "text", 4);
    ((struct item *) e->items)[0].value.u.text = (linkpy_str) {text, 4};
    ((struct item *) e->items)[1] = (struct item) {TEXT("empty"), {V_TEXT, {.text = {NULL, 0}}}};
    status_of *f = linkpy_cast(dlsym(app, "status_of"), status_of);
    static const linkpy_str want[] = {{"text", 4}, {"", 0}, {"caf\xe9", 4}, {"404", 3}};
    for (int i = 0; i < 4; i++) {
        struct status s = f(e, i);
        CHECK(s.kind == STATUS && s.u.text.len == want[i].len);
        CHECK(s.u.text.len == 0 || memcmp(s.u.text.data, want[i].data, want[i].len) == 0);
        linkpy_release(s.u.text.data);
    }
    struct status one = f(e, 0), two = f(e, 0);
    CHECK(one.u.text.data == text && two.u.text.data == text);
    char local[] = "local";
    ((struct item *) e->items)[0].value.u.text = (linkpy_str) {local, 5};
    free(text);
    linkpy_release(one.u.text.data);
    for (int i = 0; i < 100; i++)
        overwritten = memset(malloc(4), 'x', 4);
    CHECK(memcmp(two.u.text.data, "text", 4) == 0);
    linkpy_release(two.u.text.data);

    /* Memory that cannot be kept: C gets the copy that Python has. */
    one = f(e, 0);
    memset(local, 'x', 5);
    CHECK(one.kind == STATUS && one.u.text.len == 5 && memcmp(one.u.text.data, "local", 5) == 0);
    linkpy_release(one.u.text.data);
    CHECK(f(e, 4).kind == NO_STATUS && f(e, 5).kind == NO_STATUS);
    return 0;
}

static struct sized give_sized(void *self, long size) { (void) self; return (struct sized) {filled(size), size}; }
static struct sizeds give_sizeds(void *self, long n, long size)
{
    struct sizeds all = {malloc(n * sizeof(struct sized)), n};
    for (long i = 0; i < n; i++)
        all.items[i] = give_sized(self, size);
    return all;
}

static char *copy_of(const char *text) { return strcpy(malloc(strlen(text) + 1), text); }

static struct texts make_texts(const char *a, const char *b, const char *c)
{
    const char *all[] = {a, b, c};
    linkpy_str *items = malloc(3 * sizeof *items);
    for (int i = 0; i < 3; i++)
        items[i] = (linkpy_str) {copy_of(all[i]), strlen(all[i])};
    return (struct texts) {items, 3};
}

static int values(void)
{
    by_value *f = linkpy_cast(dlsym(app, "by_value"), by_value);
    const struct texts texts = make_texts("one", "caf\xe9", "");
    size_t before = 0;
    for (int i = 0; i < WARM_UP + 1000; i++) {
        round_of(i);
        if (i == WARM_UP)
            before = memory_in_use();
        const long size = i % 2 ? 60000 : 70000;
        struct reply r = f((struct giver) {give_sized, give_sizeds, NULL}, texts, size);
        CHECK(r.kind == NUMBER && r.u.number == size);
    }
    CHECK(memory_in_use() < before + GROWTH);
    return 0;
}

#ifdef WITH_ALASKA
extern void *alaska_translate(void *handle);
extern void alaska_join_thread(void);
#else
#define alaska_translate(p) (p)
#endif
static __attribute__((noinline)) unsigned long address_of_text(const struct environ *e)
{
    return (unsigned long) alaska_translate((void *) e->items[0].value.u.text.data);
}

/* Objects among many that are freed: Alaska then moves those that are left. */
enum { NEIGHBOURS = 400 };
static atomic_int wrong, moved;

static void *steady_calls(void *arg)
{
    steady *f = arg;
#ifdef WITH_ALASKA
    alaska_join_thread();
#endif
    for (int i = 1; i <= 2000 && !wrong; i++) {
        char text[20];
        const int len = sprintf(text, "text %d", i);
        void **neighbours = malloc(NEIGHBOURS * sizeof *neighbours);
        for (int j = 0; j < NEIGHBOURS; j++)
            neighbours[j] = copy_of(text);
        struct point *p = make_point(i);
        struct environ *e = make_environ(p, NULL);
        ((struct item *) e->items)[0].value.u.text = (linkpy_str) {copy_of(text), len};
        const struct texts texts = make_texts(text, text, text);
        char *name = copy_of(text), *data = copy_of(text);
        const unsigned long at = address_of_text(e);
        for (int j = 0; j < NEIGHBOURS; j++)
            free(neighbours[j]);
        free(neighbours);
        const struct reply r = f(e, p, texts, (unsigned char *) data, len, name, i);
        if (r.kind != NUMBER || r.u.number != i || p->y != i)
            wrong = 1;
        moved += address_of_text(e) != at;
    }
    return NULL;
}

static int threads(void)
{
    static const struct writer writer = {write_all, NULL};
    steady *f = linkpy_cast(dlsym(app, "steady"), steady);
    pthread_t all[4];
    for (int i = 0; i < 4; i++)
        pthread_create(&all[i], NULL, steady_calls, f);
    CHECK(linkpy_cast(dlsym(app, "in_thread"), in_thread)(&reader, &writer, 2000).kind == NUMBER);
    CHECK(linkpy_cast(dlsym(app, "by_value_in_thread"), by_value)((struct giver) {give_sized, give_sizeds, NULL}, make_texts("", "", ""), 5000).kind == NUMBER);
    for (int i = 0; i < 4; i++)
        pthread_join(all[i], NULL);
    CHECK(!wrong && linkpy_cast(dlsym(app, "still_steady"), read_point)(NULL).kind == NUMBER);
#ifdef WITH_ALASKA
    printf("moved during a call: %d\n", moved);
    CHECK(moved > 0);
#endif
    return 0;
}

static long take_back(void *self, struct taken t, struct const_inners inners)
{
    (void) self;
    long sum = t.text.len + *t.number + inners.len + (t.missing != NULL ? 1000 : 0);
    for (size_t i = 0; i < inners.len; i++)
        sum += inners.items[i].b;
    return sum;
}

static int others(void)
{
    struct lengths *l = malloc(sizeof *l);
    memset(l, 0x5a, sizeof *l);
    l->body.data = (const unsigned char *) "abc";
    l->body.len = 3;
    l->text.data = "caf\xe9";
    l->text.len = 4;
    l->inners.items = calloc(2, sizeof(struct inner));
    l->inners.items[1].b = 1;
    l->inners.len = 2;
    CHECK(linkpy_cast(dlsym(app, "lengths"), lengths)(l).kind == NUMBER);
    struct environ *e = make_environ(make_point(1), NULL);
    CHECK(linkpy_cast(dlsym(app, "echoes"), echoes)(e, l, (struct taker) {take_back, NULL}).kind == NUMBER);
    l->body.data = memset(malloc(100), 0, 100);
    l->body.len = -1;
    CHECK(linkpy_cast(dlsym(app, "negative"), lengths)(l).kind == FAILED);

    struct pointer_and_number *p = malloc(sizeof *p);
    *p = (struct pointer_and_number) {&l->inners.items[1], 5};
    CHECK(linkpy_cast(dlsym(app, "tuples"), tuples)(p).kind == NUMBER);

    static const struct tagged_inner fixed = {INNER, {{1, 2}}};
    static const struct pair fixed_pair = {1, {3, 4}};
    struct tagged_inner *other = malloc(sizeof *other);
    *other = fixed;
    struct reply r = linkpy_cast(dlsym(app, "constants"), constants)(&fixed, &fixed_pair, other);
    CHECK(r.kind == NUMBER && r.u.number == 2 && other->u.in.b == 9);
    return 0;
}

/* Two texts that begin at the same byte, one of them empty. */
static int same_address(void)
{
    struct environ *e = make_environ(make_point(1), NULL);
    char *text = copy_of("one text of some length");
    ((struct item *) e->items)[0].value.u.text = (linkpy_str) {text, 23};
    ((struct item *) e->items)[1] = (struct item) {TEXT("empty"), {V_TEXT, {.text = {text, 0}}}};
    status_of *f = linkpy_cast(dlsym(app, "status_of"), status_of);
    struct status empty = f(e, 1), full = f(e, 0);
    CHECK(empty.u.text.len == 0 && full.u.text.len == 23);
    free(text);
    for (int i = 0; i < 100; i++)
        overwritten = memset(malloc(24), 'x', 24);
    CHECK(memcmp(full.u.text.data, "one text of some length", 23) == 0);
    linkpy_release(empty.u.text.data);
    CHECK(memcmp(full.u.text.data, "one text of some length", 23) == 0);
    linkpy_release(full.u.text.data);
    return 0;
}

/* A text that an outer call lends, returned to C by an inner one. */
static struct status from_inner;
static struct reply call_give_text(void *self, linkpy_object environ)
{
    (void) self;
    from_inner = linkpy_cast(dlsym(app, "give_text"), give_text)(environ);
    return (struct reply) {NUMBER, {1}};
}
static int nested_text(void)
{
    char local[] = "local";
    struct environ *e = make_environ(make_point(1), NULL);
    ((struct item *) e->items)[0].value.u.text = (linkpy_str) {local, 5};
    CHECK(linkpy_cast(dlsym(app, "calls_back"), calls_back)(e, (struct status_caller) {call_give_text, NULL}).kind == NUMBER);
    memset(local, 'x', 5);
    CHECK(from_inner.kind == STATUS && from_inner.u.text.len == 5 && memcmp(from_inner.u.text.data, "local", 5) == 0);
    linkpy_release(from_inner.u.text.data);
    return 0;
}

/* An extern does not take memory over: it stops the program, as it cannot have the member. */
static int not_taken(void)
{
    const pid_t child = fork();
    if (child == 0) {
        close(STDERR_FILENO);
        take((struct buffer) {malloc(100), 1, 2});
        _exit(0);
    }
    int status;
    waitpid(child, &status, 0);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    return 0;
}

static long utf8_length(void *self, const linkpy_utf8 *text, linkpy_len len)
{
    (void) self;
    return len == 5 && (memcmp(text, "\xc3\xa9\xc5\x91!", 5) == 0 || memcmp(text, "caf\xc3\xa9", 5) == 0) ? 5 : -1;
}
static long latin1_length(void *self, const linkpy_latin1 *text, linkpy_len len) { (void) self; return memcmp(text, "caf\xe9", len) == 0 ? (long) len : -1; }

static int wides(void)
{
    struct wide *w = malloc(sizeof *w);
    char *data = malloc(5);
    memcpy(data, "\xc3\xa9\xc5\x91!", 5);
    *w = (struct wide) {{data, 5}, TEXT("caf\xe9")};
    wide *f = linkpy_cast(dlsym(app, "wide"), wide);
    for (int i = 0; i < 4; i++) {
        struct wide_text r = f(w, (struct wide_taker) {utf8_length, latin1_length, NULL}, i);
        CHECK(r.kind == WIDE && r.u.text.len == 5 && memcmp(r.u.text.data, i % 2 ? "caf\xc3\xa9" : "\xc3\xa9\xc5\x91!", 5) == 0);
        linkpy_release(r.u.text.data);
    }
    return 0;
}

int main(void)
{
    app = dlopen("app.py", RTLD_LAZY);
    CHECK(app != NULL);
    if (getenv("BY_REFERENCE_FAILS") != NULL) {
        CHECK(linkpy_cast(dlsym(app, "read_point"), read_point)(make_point(1)).kind == FAILED);
        return 0;
    }
    if (structs() || typed() || members() || arguments() || calls() || gives() || given_back() || texts() || values() || others() || same_address() || nested_text() || threads()
        || not_taken() || wides())
        return 1;
    printf("by_reference: ok\n");
    return 0;
}
