// Plays LinkPy and the C program behind it: calls pycallocs' interface for LinkPy
// (common/linkpy_proxies.h) with memory of every kind. Used through ctypes.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../../../common/linkpy_proxies.h"

extern void alaska_add_handle_callee(void *fn) __attribute__((weak));
extern void *alaska_translate(void *ptr) __attribute__((weak));

struct text { const char *data; size_t len; };
struct unknown_to_liballocs;

static const struct linkpy_shape text_shape = {
    .type = "text", .size = sizeof(struct text), .kind = LINKPY_TEXT,
    .data = offsetof(struct text, data), .len = offsetof(struct text, len) };
static const struct linkpy_shape nameless_shape = {
    .type = "no_such_struct", .size = sizeof(struct text), .kind = LINKPY_TEXT,
    .data = offsetof(struct text, data), .len = offsetof(struct text, len) };
static const struct linkpy_shape resized_shape = {
    .type = "text", .size = sizeof(struct text) + 8, .kind = LINKPY_TEXT,
    .data = offsetof(struct text, data), .len = offsetof(struct text, len) };

static const struct linkpy_proxies *api;

void setup(const struct linkpy_proxies *proxies)
{
    api = proxies;
    if (&alaska_add_handle_callee)
    {
        alaska_add_handle_callee((void *) api->lend);
        alaska_add_handle_callee((void *) api->lend_data);
        alaska_add_handle_callee((void *) api->adopt);
        alaska_add_handle_callee((void *) api->hold);
    }
}

_Bool has_alaska(void) { return &alaska_translate != 0; }

// Blocks that C keeps, by number.
static char *blocks[4];

void set_block(int i, const char *bytes, size_t n)
{
    blocks[i] = malloc(n);
    memcpy(blocks[i], bytes, n);
}
void poke(int i, size_t at, char c) { blocks[i][at] = c; }
int peek(int i, size_t at) { return (unsigned char) blocks[i][at]; }
void free_block(int i) { free(blocks[i]); blocks[i] = 0; }

void *lend_text(int i, size_t from, size_t len, void *call)
{
    struct text t = { blocks[i] + from, len };
    return api->lend(&t, &text_shape, 0, call);
}
// Lengths that are no size_t, with something else in the bytes after them.
struct int_text { const char *data; int len; int other; };
struct byte_text { const char *data; unsigned char len, other[7]; };
void *lend_int_text(int len, void *call)
{
    static const struct linkpy_shape shape = {
        .size = sizeof(struct int_text), .kind = LINKPY_TEXT, .len = offsetof(struct int_text, len), .len_size = -4 };
    struct int_text t = { blocks[0], len, 0x5a5a5a5a };
    return api->lend(&t, &shape, 0, call);
}
void *lend_byte_text(int len, void *call)
{
    static const struct linkpy_shape shape = {
        .size = sizeof(struct byte_text), .kind = LINKPY_TEXT, .len = offsetof(struct byte_text, len), .len_size = 1 };
    struct byte_text t = { blocks[0], len, "xxxxxx" };
    return api->lend(&t, &shape, 0, call);
}
int stays(PyObject *object)
{
    void *data;
    size_t len;
    return api->data_of(object, &data, &len);
}

void *lend_wrong_shape(int which, void *call)
{
    struct text t = { "", 0 };
    return api->lend(&t, which ? &resized_shape : &nameless_shape, 0, call);
}
void *lend_block(int i, size_t from, size_t len, int kind, void *call)
{
    return api->lend_data(blocks[i] + from, len, kind, 0, call);
}
void *lend_null(size_t len, int kind, void *call) { return api->lend_data(0, len, kind, 0, call); }
void *lend_static(size_t len, void *call) { return api->lend_data("static text", len, LINKPY_TEXT, 0, call); }

void *lend_const(void *call) { return api->lend_data("const", 5, LINKPY_BYTES, LINKPY_READONLY, call); }

static char *shared;
void *lend_shared(void *call)
{
    if (!shared) shared = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    strcpy(shared, "/hello?x=1");
    return api->lend_data(shared, 6, LINKPY_TEXT, 0, call);
}

void *adopt_new(size_t n, int fill, ptrdiff_t len)
{
    unsigned char *block = malloc(n);
    memset(block, fill, n);
    return api->adopt(block, len);
}

void *hold_block(int i) { return api->hold(blocks[i]); }
// C is done with the block, and looks at it all the same
static char *let_go;
void free_held(int i) { let_go = blocks[i]; free(blocks[i]); blocks[i] = 0; }
int held_byte(size_t at) { return (unsigned char) let_go[at]; }
void *hold_static(void) { static char fixed[8]; return api->hold(fixed); }

unsigned long raw(int i) { return (unsigned long) (&alaska_translate ? alaska_translate(blocks[i]) : blocks[i]); }

// Neighbours for a block that is to move: call fill, make the block, call thin. The
// next time Alaska compacts the heap, which it does every 50 ms, the block goes to one
// of the places that thin freed.
enum { COUNT = 100 };
static char *neighbours[COUNT];

void fill(size_t n)
{
    for (int i = 0; i < COUNT; i++) { neighbours[i] = malloc(n); neighbours[i][0] = 1; }
}
void thin(void)
{
    for (int i = 0; i < COUNT; i++) { free(neighbours[i]); neighbours[i] = 0; }
}
