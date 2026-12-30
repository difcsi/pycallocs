// What a call lends to Python in memory of every kind, and what becomes of that memory
// afterwards. Plays LinkPy and the C program (common/linkpy_proxies.h). Used through ctypes.
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../../../common/linkpy_proxies.h"

extern void alaska_add_handle_callee(void *fn) __attribute__((weak));
extern void Py_IncRef(PyObject *object);
extern void Py_DecRef(PyObject *object);
extern PyObject *PyLong_FromLong(long value);

struct kept_text { const char *data; size_t len; };
struct kept_value { int kind; union { struct kept_text text; long number; PyObject *object; } u; };
struct kept_entry { struct kept_text key; struct kept_value value; };
struct kept_dict { const struct kept_entry *items; size_t len; };
struct kept_texts { const struct kept_text *items; size_t len; };
struct kept_node { int number; struct kept_text name; struct kept_node *next; };

static const struct linkpy_proxies *api;
static PyObject *read_value(void *address, int flags, PyObject *call);

static const struct linkpy_shape text_shape = {
    .type = "kept_text", .size = sizeof(struct kept_text), .kind = LINKPY_TEXT,
    .data = offsetof(struct kept_text, data), .len = offsetof(struct kept_text, len) };
static const struct linkpy_shape value_shape = {
    .type = "kept_value", .size = sizeof(struct kept_value), .kind = LINKPY_VALUE, .value = read_value };
static const struct linkpy_slot entry_slots[] = {
    { .offset = offsetof(struct kept_entry, key), .shape = &text_shape },
    { .offset = offsetof(struct kept_entry, value), .shape = &value_shape } };
static const struct linkpy_shape dict_shape = {
    .type = "kept_dict", .size = sizeof(struct kept_dict), .kind = LINKPY_DICT,
    .data = offsetof(struct kept_dict, items), .len = offsetof(struct kept_dict, len),
    .item_size = sizeof(struct kept_entry), .slots = entry_slots, .slot_count = 2 };
static const struct linkpy_slot text_item = { .shape = &text_shape };
static const struct linkpy_shape texts_shape = {
    .type = "kept_texts", .size = sizeof(struct kept_texts), .kind = LINKPY_LIST,
    .data = offsetof(struct kept_texts, items), .len = offsetof(struct kept_texts, len),
    .item_size = sizeof(struct kept_text), .slots = &text_item, .slot_count = 1 };
static const struct linkpy_shape node_shape;
static const struct linkpy_slot node_slots[] = {
    { "number", offsetof(struct kept_node, number) },
    { "name", offsetof(struct kept_node, name), 0, &text_shape },
    { "next", offsetof(struct kept_node, next), LINKPY_POINTER, &node_shape } };
static const struct linkpy_shape node_shape = {
    .type = "kept_node", .size = sizeof(struct kept_node), .kind = LINKPY_MEMBERS, .slots = node_slots, .slot_count = 3 };

static PyObject *read_value(void *address, int flags, PyObject *call)
{
    struct kept_value *v = address;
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
    if (&alaska_add_handle_callee)
    {
        alaska_add_handle_callee((void *) api->lend);
        alaska_add_handle_callee((void *) api->lend_data);
    }
}

enum { HEAP, STATIC, SHARED, PAGE = 4096 };

static char *heap, *shared;
static char fixed[64];
static struct kept_entry *entries;
static PyObject *object;

// "heap text", "fixed text", "shared text"
static char *place(int where)
{
    static const char *const names[] = { "heap text", "fixed text", "shared text" };
    char *p;
    if (where == HEAP) p = heap = malloc(64);
    else if (where == STATIC) p = fixed;
    else p = shared = mmap(0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    strcpy(p, names[where]);
    return p;
}

void *lend_text(int where, void *call)
{
    char *p = place(where);
    return api->lend_data(p, strlen(p), LINKPY_TEXT, 0, call);
}
void *lend_bytes(int where, void *call)
{
    char *p = place(where);
    return api->lend_data(p, strlen(p), LINKPY_BYTES, 0, call);
}
void *address_of(int where) { return where == HEAP ? heap : where == STATIC ? fixed : shared; }

static void text(struct kept_text *t, const char *data, size_t len) { t->data = data; t->len = len; }

// As a web server's: the struct on the stack, the array on the heap with room for names
// behind the entries, a value in shared memory, one on the heap, one static, a number, an object.
static struct kept_dict make_dict(PyObject *some)
{
    entries = malloc(5 * sizeof(struct kept_entry) + 16);
    char *names = (char *) (entries + 5);
    memcpy(names, "HTTP_HOST", 9);
    text(&entries[0].key, "shared", 6); entries[0].value.kind = 1; text(&entries[0].value.u.text, place(SHARED), 11);
    text(&entries[1].key, names, 9); entries[1].value.kind = 1; text(&entries[1].value.u.text, place(HEAP), 9);
    text(&entries[2].key, "static", 6); entries[2].value.kind = 1; text(&entries[2].value.u.text, place(STATIC), 10);
    text(&entries[3].key, "number", 6); entries[3].value.kind = 2; entries[3].value.u.number = 5;
    text(&entries[4].key, "object", 6); entries[4].value.kind = 3; entries[4].value.u.object = some;
    object = some;
    Py_IncRef(object);
    struct kept_dict d = { entries, 5 };
    return d;
}
void *lend_dict(PyObject *some, void *call)
{
    struct kept_dict d = make_dict(some);
    return api->lend(&d, &dict_shape, 0, call);
}
void *entries_address(void) { return entries; }
void set_entry_number(long n) { entries[3].value.u.number = n; }
void break_text(int i) { entries[i].value.u.text.data = 0; }
int shared_byte(int i) { return shared[i]; }
void set_shared_byte(int i, char c) { shared[i] = c; }

// Its items and texts on this function's stack; what Python makes of it is asked for
// before this returns.
void *with_stack(PyObject *(*f)(PyObject *lent, PyObject *call), void *call)
{
    char one[8], two[8];
    strcpy(one, "one"); strcpy(two, "two");
    struct kept_text items[2] = { { one, 3 }, { two, 3 } };
    struct kept_texts t = { items, 2 };
    PyObject *lent = api->lend(&t, &texts_shape, 0, call), *result = f(lent, call);
    Py_DecRef(lent);
    api->end(call);
    memset(one, 'X', 8); memset(two, 'X', 8); memset(items, 0, sizeof items);
    return result;
}

// n texts of 0 to 1499 characters, every other one in shared memory, the rest in one block.
enum { MANY = 400, LONGEST = 1500 };
static char *many_shared, *many_heap;
static struct kept_text *many_items;
void *lend_many(void *call)
{
    many_shared = mmap(0, MANY * LONGEST, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    many_heap = malloc(MANY * LONGEST);
    struct kept_text *items = many_items = malloc(MANY * sizeof *items);
    char *at[2] = { many_shared, many_heap };
    for (int i = 0; i < MANY; i++)
    {
        const size_t len = i * 37 % LONGEST;
        memset(at[i % 2], 'a' + i % 26, len);
        text(&items[i], at[i % 2], len);
        at[i % 2] += len;
    }
    struct kept_texts t = { items, MANY };
    return api->lend(&t, &texts_shape, 0, call);
}
// C is done with them
void end_many(void)
{
    munmap(many_shared, MANY * LONGEST);
    free(many_heap);
    free(many_items);
}

static struct kept_node *first;
void *lend_nodes(void *call)
{
    first = malloc(sizeof *first);
    struct kept_node *second = malloc(sizeof *second);
    first->number = 1; text(&first->name, place(SHARED), 11); first->next = second;
    second->number = 2; text(&second->name, "second", 6); second->next = first;
    return api->lend(first, &node_shape, 0, call);
}
void set_number(int n) { first->number = n; }
void break_name(void) { first->name.data = 0; }
void free_nodes(void) { free(first->next); free(first); first = 0; }

extern void PyErr_SetObject(PyObject *type, PyObject *value);
extern PyObject *PyExc_KeyError;
extern PyObject *PyErr_Occurred(void);
// The application raised, and the call ends. Returns with the exception.
int end_raising(PyObject *call, PyObject *error)
{
    PyErr_SetObject(PyExc_KeyError, error);
    api->end(call);
    return 0;
}

// What C does with its memory after the call: writes over it, and gives it back.
// (Through a pointer: clang drops a memset that a free follows.)
static void *(*volatile fill)(void *, int, size_t) = memset;
void spoil(void)
{
    if (heap) { fill(heap, 'H', 64); free(heap); heap = 0; }
    fill(fixed, 'F', 32);
    if (entries)
    {
        // All but the tags: a number is still one, and read again
        for (int i = 0; i < 5; i++) { fill(&entries[i].key, 0, sizeof entries[i].key); fill(&entries[i].value.u, 0, sizeof entries[i].value.u); }
        free(entries);
        entries = 0;
        Py_DecRef(object);
    }
    if (shared) { fill(shared, 'S', PAGE); munmap(shared, PAGE); shared = 0; }
}
