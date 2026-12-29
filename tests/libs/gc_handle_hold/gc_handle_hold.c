// Fixture for the gc_handle_hold test: a proxy holds an Alaska object through
// its lifetime policy, so the object outlives C's free while Python holds it,
// and is collected once neither Python nor C refers to it.
//
// Hard-depends on the Alaska runtime, as relocate does; no system headers.

extern void *malloc(__SIZE_TYPE__ sz);
extern void free(void *ptr);
extern void *alaska_translate(void *ptr);
extern void *alaska_object_base(void *backing);
extern int alaska_liballocs_held(void *backing_base) __attribute__((weak));
extern unsigned long alaska_collect_cycles(void) __attribute__((weak));

struct node { int value; struct node *next; };

struct node *slot;

struct node *make_node(void)
{
    struct node *n = malloc(sizeof *n);
    n->value = 1;
    n->next = 0;
    return n;
}

void free_node(struct node *n)
{
    free(n);
}

void set_slot(struct node *n)
{
    slot = n;
}

// Takes the object out of the slot, and works on: only this call refers to it, on
// whatever thread it was made. Its memory, if it is freed, is used again.
extern int usleep(unsigned usecs);
extern void alaska_join_thread(void) __attribute__((weak));

_Bool threads_can_join(void)
{
    return &alaska_join_thread != 0;
}

int take_slot(int ms)
{
    struct node *n = slot;
    slot = 0;
    usleep(ms * 1000);
    for (int i = 0; i < 64; ++i)
    {
        struct node *other = malloc(sizeof *other);
        other->value = -1;
    }
    return n->value;
}

void clear_slot(void)
{
    slot = 0;
}

unsigned long raw(struct node *n)
{
    return (unsigned long) alaska_translate(n);
}

// Whether Alaska still has an object at this raw address.
_Bool live(unsigned long addr)
{
    return alaska_object_base((void *) addr) == (void *) addr;
}

// Whether a holder other than the owner (a policy bit other than 0) is on it.
// An Alaska that cannot tell (dev-rc) is taken at its word.
_Bool held(struct node *n)
{
    return !&alaska_liballocs_held || alaska_liballocs_held(alaska_translate(n));
}

_Bool has_collector(void)
{
    return &alaska_collect_cycles != 0;
}

void collect(void)
{
    alaska_collect_cycles();
}

// A pointer in C memory to an interior address of an object: Python reads it
// through the cell, which C then clears.
struct pair { int a; int b; };

static int **cell;

struct pair *make_pair(void)
{
    struct pair *p = malloc(sizeof *p);
    p->a = 3;
    p->b = 4;
    return p;
}

int **pair_cell(struct pair *p)
{
    if (!cell) cell = malloc(sizeof *cell);
    *cell = &p->b;
    return cell;
}

void clear_cell(void)
{
    *cell = 0;
}

void free_pair(struct pair *p)
{
    free(p);
}

unsigned long raw_pair(struct pair *p)
{
    return (unsigned long) alaska_translate(p);
}

// An object from an allocation site liballocs does not know (Alaska's own
// halloc, not the wrapper that notes this file's sites), reached only through a
// pointer cell, which C then clears.
#ifdef ALASKA_PREFIXED_NAMES
#define HALLOC "alaska_halloc"
#else
#define HALLOC "halloc"
#endif
extern void *dlsym(void *handle, const char *name);
struct uniqtype;
extern struct uniqtype *__liballocs_get_alloc_type(void *obj);

static void *untyped;
static int **untyped_slot;

int **untyped_cell(void)
{
    void *(*get_block)(__SIZE_TYPE__) = dlsym(0, HALLOC);
    untyped = get_block(2 * sizeof (int));
    int *q = (int *) untyped + 1;
    *q = 42;
    if (!untyped_slot) untyped_slot = malloc(sizeof *untyped_slot);
    *untyped_slot = q;
    return untyped_slot;
}

unsigned long raw_untyped(void)
{
    return (unsigned long) alaska_translate(untyped);
}

_Bool untyped_has_type(void)
{
    return __liballocs_get_alloc_type(alaska_translate(untyped)) != 0;
}

void free_untyped(void)
{
    *untyped_slot = 0;
    free(untyped);
    untyped = 0;
}

int through(int *q)
{
    return *q;
}
