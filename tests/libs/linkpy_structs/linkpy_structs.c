// Structs, lists and dicts lent through pycallocs' interface for LinkPy
// (common/linkpy_proxies.h), as LinkPy's shapes describe them. Used through ctypes.
#include <stdlib.h>
#include <string.h>
#include "../../../common/linkpy_proxies.h"

extern void alaska_add_handle_callee(void *fn) __attribute__((weak));
extern void Py_IncRef(PyObject *object);
extern PyObject *PyLong_FromLong(long value);

struct shape_text { const char *data; size_t len; };
struct shape_value { int kind; union { struct shape_text text; long number; PyObject *object; } u; };
struct shape_entry { struct shape_text key; struct shape_value value; };
struct shape_dict { const struct shape_entry *items; size_t len; };
struct shape_texts { const struct shape_text *items; size_t len; };
struct shape_ints { int *items; size_t len; };
struct shape_count { int id; long count; };
struct shape_counts { struct shape_count *items; size_t len; };
struct shape_inner { short a; const char *data; size_t len; };
struct shape_all
{
    int number;
    double real;
    struct shape_text name;
    struct shape_texts lines;
    struct shape_ints ints;
    struct shape_inner inner;
    struct shape_all *next;
    struct shape_counts counts;
};

static const struct linkpy_proxies *api;

static PyObject *read_value(void *address, int flags, PyObject *call);
static int last_flags;

#define TEXT(t, s, d, l) { .type = t, .size = s, .kind = LINKPY_TEXT, .data = d, .len = l }
static const struct linkpy_shape text_shape = TEXT("shape_text", sizeof(struct shape_text),
    offsetof(struct shape_text, data), offsetof(struct shape_text, len));
static const struct linkpy_shape value_shape = {
    .type = "shape_value", .size = sizeof(struct shape_value), .kind = LINKPY_VALUE, .value = read_value };
static const struct linkpy_slot entry_slots[] = {
    { .offset = offsetof(struct shape_entry, key), .shape = &text_shape },
    { .offset = offsetof(struct shape_entry, value), .shape = &value_shape } };
static const struct linkpy_shape dict_shape = {
    .type = "shape_dict", .size = sizeof(struct shape_dict), .kind = LINKPY_DICT,
    .data = offsetof(struct shape_dict, items), .len = offsetof(struct shape_dict, len),
    .item_size = sizeof(struct shape_entry), .slots = entry_slots, .slot_count = 2 };
static const struct linkpy_slot text_item = { .shape = &text_shape };
static const struct linkpy_shape texts_shape = {
    .type = "shape_texts", .size = sizeof(struct shape_texts), .kind = LINKPY_LIST,
    .data = offsetof(struct shape_texts, items), .len = offsetof(struct shape_texts, len),
    .item_size = sizeof(struct shape_text), .slots = &text_item, .slot_count = 1 };
static const struct linkpy_slot int_item = { 0 };
static const struct linkpy_shape ints_shape = {
    .type = "shape_ints", .size = sizeof(struct shape_ints), .kind = LINKPY_LIST,
    .data = offsetof(struct shape_ints, items), .len = offsetof(struct shape_ints, len),
    .item_size = sizeof(int), .slots = &int_item, .slot_count = 1 };
static const struct linkpy_slot count_slots[] = {
    { .offset = offsetof(struct shape_count, id) }, { .offset = offsetof(struct shape_count, count) } };
static const struct linkpy_shape counts_shape = {
    .type = "shape_counts", .size = sizeof(struct shape_counts), .kind = LINKPY_DICT,
    .data = offsetof(struct shape_counts, items), .len = offsetof(struct shape_counts, len),
    .item_size = sizeof(struct shape_count), .slots = count_slots, .slot_count = 2 };
static const struct linkpy_shape pair_shape = TEXT(0, 0, offsetof(struct shape_inner, data), offsetof(struct shape_inner, len));
static const struct linkpy_slot inner_slots[] = {
    { "a", offsetof(struct shape_inner, a) }, { "data", 0, 0, &pair_shape } };
static const struct linkpy_shape inner_shape = {
    .type = "shape_inner", .size = sizeof(struct shape_inner), .kind = LINKPY_MEMBERS, .slots = inner_slots, .slot_count = 2 };
static const struct linkpy_shape all_shape;
static const struct linkpy_slot all_slots[] = {
    { "number", offsetof(struct shape_all, number) },
    { "real", offsetof(struct shape_all, real) },
    { "name", offsetof(struct shape_all, name), 0, &text_shape },
    { "lines", offsetof(struct shape_all, lines), 0, &texts_shape },
    { "ints", offsetof(struct shape_all, ints), 0, &ints_shape },
    { "inner", offsetof(struct shape_all, inner), 0, &inner_shape },
    { "next", offsetof(struct shape_all, next), LINKPY_POINTER, &all_shape },
    { "counts", offsetof(struct shape_all, counts), 0, &counts_shape } };
static const struct linkpy_shape all_shape = {
    .type = "shape_all", .size = sizeof(struct shape_all), .kind = LINKPY_MEMBERS, .slots = all_slots, .slot_count = 8 };

// A pointer to structs and its length among other members: the list has no type of its own
struct shape_loose { int id; struct shape_count *items; size_t len; unsigned char byte; signed char tiny; };
static const struct linkpy_slot count_members[] = {
    { "id", offsetof(struct shape_count, id) }, { "count", offsetof(struct shape_count, count) } };
static const struct linkpy_shape count_shape = {
    .type = "shape_count", .size = sizeof(struct shape_count), .kind = LINKPY_MEMBERS, .slots = count_members, .slot_count = 2 };
static const struct linkpy_slot loose_item = { .shape = &count_shape };
static const struct linkpy_shape loose_list = {
    .kind = LINKPY_LIST, .data = offsetof(struct shape_loose, items), .len = offsetof(struct shape_loose, len),
    .item_size = sizeof(struct shape_count), .slots = &loose_item, .slot_count = 1 };
static const struct linkpy_slot loose_slots[] = { { "id", offsetof(struct shape_loose, id) }, { "items", 0, 0, &loose_list },
    { "byte", offsetof(struct shape_loose, byte) }, { "tiny", offsetof(struct shape_loose, tiny) } };
static const struct linkpy_shape loose_shape = {
    .type = "shape_loose", .size = sizeof(struct shape_loose), .kind = LINKPY_MEMBERS, .slots = loose_slots, .slot_count = 4 };

static PyObject *read_value(void *address, int flags, PyObject *call)
{
    last_flags = flags;
    struct shape_value *v = address;
    switch (v->kind)
    {
        case 1: return api->lend(&v->u.text, &text_shape, 0, call);
        case 2: return PyLong_FromLong(v->u.number);
        default: Py_IncRef(v->u.object); return v->u.object;
    }
}

void setup(const struct linkpy_proxies *proxies)
{
    api = proxies;
    if (&alaska_add_handle_callee) alaska_add_handle_callee((void *) api->lend);
}

// The dict, built up entry by entry; its texts are copies of what it is given.
enum { ROOM = 40 };
static struct shape_entry *entries;
static size_t count;

static char *copy(const char *s)
{
    size_t n = strlen(s);
    char *c = malloc(n + 1);
    memcpy(c, s, n + 1);
    return c;
}
static struct shape_entry *add(const char *key)
{
    if (!entries) entries = malloc(ROOM * sizeof(struct shape_entry));
    struct shape_entry *e = &entries[count++];
    e->key.data = copy(key);
    e->key.len = strlen(key);
    return e;
}
void add_text(const char *key, const char *value)
{
    struct shape_entry *e = add(key);
    e->value.kind = 1;
    e->value.u.text.data = copy(value);
    e->value.u.text.len = strlen(value);
}
void add_number(const char *key, long value) { struct shape_entry *e = add(key); e->value.kind = 2; e->value.u.number = value; }
void add_object(const char *key, PyObject *value) { struct shape_entry *e = add(key); e->value.kind = 3; e->value.u.object = value; }
void set_number(size_t i, long value) { entries[i].value.u.number = value; }
void point_to(size_t i, const char *text) { entries[i].value.u.text.data = copy(text); entries[i].value.u.text.len = strlen(text); }
long entry_kind(size_t i) { return entries[i].value.kind; }
void restart(void) { entries = 0; count = 0; }
void *lend_dict(void *call)
{
    struct shape_dict d = { entries, count };
    return api->lend(&d, &dict_shape, 0, call);
}
void *lend_long_dict(void *call)
{
    struct shape_dict d = { entries, ROOM + 1 };
    return api->lend(&d, &dict_shape, 0, call);
}

static struct shape_all *all;
void *lend_all(void *call)
{
    all = malloc(sizeof(struct shape_all));
    all->number = 7;
    all->real = 2.5;
    all->name.data = "a name";
    all->name.len = 6;
    struct shape_text *lines = malloc(3 * sizeof(struct shape_text));
    for (int i = 0; i < 3; i++) { lines[i].data = &"one\0two\0six"[4 * i]; lines[i].len = 3; }
    all->lines.items = lines;
    all->lines.len = 3;
    all->ints.items = malloc(4 * sizeof(int));
    for (int i = 0; i < 4; i++) all->ints.items[i] = 10 * i;
    all->ints.len = 4;
    all->inner.a = -3;
    all->inner.data = "inner text";
    all->inner.len = 5;
    struct shape_all *other = malloc(sizeof(struct shape_all));
    memset(other, 0, sizeof(struct shape_all));
    other->number = 8;
    other->next = all;
    all->next = other;
    all->counts.items = malloc(2 * sizeof(struct shape_count));
    all->counts.items[0].id = 5; all->counts.items[0].count = 50;
    all->counts.items[1].id = 6; all->counts.items[1].count = 60;
    all->counts.len = 2;
    return api->lend(all, &all_shape, 0, call);
}
void *lend_const(void *call)
{
    static const struct shape_all fixed = { .number = 3, .inner = { .a = 4 } };
    return api->lend((void *) &fixed, &all_shape, LINKPY_READONLY, call);
}
// Two nodes that lead to each other, once through const, and two dicts, both empty.
struct shape_ring { int id; struct shape_ring *next; const struct shape_ring *prev; struct shape_counts one, other; };
static const struct linkpy_shape ring_shape;
static const struct linkpy_slot ring_slots[] = {
    { "id", offsetof(struct shape_ring, id) },
    { "next", offsetof(struct shape_ring, next), LINKPY_POINTER, &ring_shape },
    { "prev", offsetof(struct shape_ring, prev), LINKPY_POINTER | LINKPY_READONLY, &ring_shape },
    { "one", offsetof(struct shape_ring, one), 0, &counts_shape },
    { "other", offsetof(struct shape_ring, other), 0, &counts_shape } };
static const struct linkpy_shape ring_shape = {
    .type = "shape_ring", .size = sizeof(struct shape_ring), .kind = LINKPY_MEMBERS, .slots = ring_slots, .slot_count = 5 };
void *lend_ring(void *call)
{
    struct shape_ring *a = malloc(sizeof(struct shape_ring)), *b = malloc(sizeof(struct shape_ring));
    memset(a, 0, sizeof(struct shape_ring));
    memset(b, 0, sizeof(struct shape_ring));
    a->id = 1; a->next = b; a->prev = b;
    b->id = 2; b->next = a; b->prev = a;
    return api->lend(a, &ring_shape, 0, call);
}

int value_flags(void) { return last_flags; }
void *lend_const_dict(void *call)
{
    static struct linkpy_shape fixed;
    fixed = dict_shape;
    fixed.flags = LINKPY_READONLY;
    struct shape_dict d = { entries, count };
    return api->lend(&d, &fixed, 0, call);
}

static struct shape_loose *loose;
void *lend_loose(void *call)
{
    loose = malloc(sizeof(struct shape_loose));
    loose->id = 1;
    loose->items = malloc(2 * sizeof(struct shape_count));
    for (int i = 0; i < 2; i++) { loose->items[i].id = i; loose->items[i].count = 100 * i; }
    loose->len = 2;
    loose->byte = 200;
    loose->tiny = -3;
    return api->lend(loose, &loose_shape, 0, call);
}
long loose_count(int i) { return loose->items[i].count; }
int number(void) { return all->number; }
void set_all_number(int n) { all->number = n; }
int int_at(int i) { return all->ints.items[i]; }
