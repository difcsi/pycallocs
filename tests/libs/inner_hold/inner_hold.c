// Fixture for the inner_hold test: a proxy of an interior address, read through
// a pointer cell, must not let go of the object its base proxy holds.
// No system headers, so that the Alaska backend can build it too.

extern void *malloc(__SIZE_TYPE__ sz);
extern void free(void *ptr);

struct pair { int a; int b; };

static int **cell;

// The cell is typed as one pointer (heap objects are typed as arrays): taken
// from a static of that type.
struct uniqtype;
extern struct uniqtype *__liballocs_get_alloc_type(void *obj);
extern void __liballocs_set_alloc_type(void *obj, const struct uniqtype *type);
static int *one_pointer;
static int **two_pointer;

// An object's address as an integer: under Alaska its raw one, as in
// gc_handle_hold, since a handle has bit 63 set and a Lua integer is signed.
extern void *alaska_translate(void *ptr) __attribute__((weak));
extern void *alaska_object_base(void *backing) __attribute__((weak));

static unsigned long address(void *p)
{
    return (unsigned long) (&alaska_translate ? alaska_translate(p) : p);
}

struct pair *make_pair(void)
{
    struct pair *p = malloc(sizeof *p);
    p->a = 3;
    p->b = 4;
    return p;
}

int **pair_cell(struct pair *p)
{
    if (!cell)
    {
        cell = malloc(sizeof *cell);
        __liballocs_set_alloc_type(cell, __liballocs_get_alloc_type(&one_pointer));
    }
    *cell = &p->b;
    return cell;
}

unsigned long pair_addr(struct pair *p)
{
    return address(p);
}

// Whether objects are Alaska handles.
_Bool handles(void)
{
    return (long) cell < 0;
}

// Alaska's collector, which frees what C freed while C memory still referred
// to it, once nothing does.
extern unsigned long alaska_collect_cycles(void) __attribute__((weak));

_Bool has_collector(void)
{
    return &alaska_collect_cycles != 0;
}

void collect(void)
{
    alaska_collect_cycles();
}

void free_pair(struct pair *p)
{
    free(p);
}

// Whether the memory at addr was freed: under Alaska, whose freed handles are
// not handed out again, whether no object starts there any more, which holds
// while nothing of its size is allocated between the free and the check; else
// whether a malloc of the same size right after gets it back, and overwrites it.
_Bool freed(unsigned long addr)
{
    if (&alaska_object_base) return alaska_object_base((void *) addr) != (void *) addr;
    struct pair *q = malloc(sizeof *q);
    q->a = 7;
    q->b = 7;
    return (unsigned long) q == addr;
}

// A cell pointing at a cell pointing at an object nobody proxies: C frees the
// middle cell while Python holds its proxy.
static int **middle;

int ***cell_chain(void)
{
    struct pair *p = make_pair();
    middle = malloc(sizeof *middle);
    __liballocs_set_alloc_type(middle, __liballocs_get_alloc_type(&one_pointer));
    *middle = &p->a;
    int ***outer = malloc(sizeof *outer);
    __liballocs_set_alloc_type(outer, __liballocs_get_alloc_type(&two_pointer));
    *outer = middle;
    return outer;
}

void free_middle(void)
{
    free(middle);
}

// An interior pointer into a block liballocs has no type for (allocated
// inside libc), whose base proxy is a byte array that only holds it.
extern char *strdup(const char *s);
static char *block;

int **untyped_cell(void)
{
    block = strdup("0123456789abcde");
    ((int *) block)[1] = 42;
    int **c = malloc(sizeof *c);
    __liballocs_set_alloc_type(c, __liballocs_get_alloc_type(&one_pointer));
    *c = (int *) block + 1;
    return c;
}

void free_block(void)
{
    free(block);
}

int through_cell(int **c)
{
    return **c;
}

int through(int *q)
{
    return *q;
}

// A cell holding NULL.
static int **empty;

int **null_cell(void)
{
    if (!empty)
    {
        empty = malloc(sizeof *empty);
        __liballocs_set_alloc_type(empty, __liballocs_get_alloc_type(&one_pointer));
        *empty = 0;
    }
    return empty;
}

// A void * into another untyped block.
static char *loose;

void *untyped_void(void)
{
    if (!loose) loose = strdup("0123456789abcde");
    return loose + 4;
}

unsigned long block_addr(void)
{
    return address(loose);
}

unsigned long addr_of(void *v)
{
    return address(v);
}

// A void * to the start of that block.
void *untyped_void_base(void)
{
    if (!loose) loose = strdup("0123456789abcde");
    return loose;
}
