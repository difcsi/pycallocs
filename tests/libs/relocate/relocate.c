// Fixture for the "relocate" test: prove a pycallocs proxy survives an Alaska
// backing relocation.
//
// Under the full Alaska handle transform, malloc() hands back a stable *handle*
// whose backing memory the allocator/GC may move. hrealloc() forces such a move
// while keeping the handle (and its liballocs lifetime-policy insert) intact, so a
// pycallocs proxy -- which indexes by handle and is kept alive by a liballocs
// lifetime policy -- must keep reading and writing correctly across the move.
//
// The grow target stays in the handle regime (<= page_size/2, Alaska's huge-object
// threshold) so hrealloc takes the handle->handle path: the SAME handle is kept and
// only the backing is relocated. (A huge grow would instead free the handle and
// return a different pointer -- not an in-place handle move.)
//
// This fixture HARD-depends on the Alaska runtime: hrealloc()/alaska_translate()
// are plain (non-weak) externs, so if Alaska is absent the .so fails to load. That
// is intentional -- CMake only builds/registers it under Alaska. It includes NO
// system headers: allocscc's Alaska (clang) backend exposes native _Float* types
// CIL cannot parse, so everything needed is forward-declared via __SIZE_TYPE__.

extern void *malloc(__SIZE_TYPE__ sz);
#ifdef ALASKA_PREFIXED_NAMES
#define hrealloc alaska_hrealloc
#endif
extern void *hrealloc(void *handle, __SIZE_TYPE__ sz);
extern void *alaska_translate(void *ptr);

struct point { int x; int y; };

struct point *make_point(int x, int y)
{
    struct point *p = malloc(sizeof *p);
    p->x = x;
    p->y = y;
    return p;
}

// The raw (translated) backing address of a handle, as an integer. Lets the test
// observe that the backing genuinely moved.
unsigned long backing_addr(struct point *p)
{
    return (unsigned long) alaska_translate(p);
}

// Grow the backing to a different size class so the allocator relocates it, while
// staying under the huge-object threshold so the handle is preserved. Returns void
// on purpose: the handle is unchanged, and the proxy's liballocs lifetime policy
// (whose insert hrealloc relocates with the object) keeps the object alive, so the
// caller needs no update -- the proxy stays oblivious to the move.
void relocate_point(struct point *p)
{
    hrealloc(p, 1024);
}

// An array resized in place. hrealloc() keeps the handle and gives it a backing
// of the new size; liballocs must then answer for the object at its NEW address,
// with the NEW requested size and the element type it had -- not Alaska's slot
// size, which is rounded up to 16 and includes liballocs' own 8-byte trailer.
// The sizes below are chosen so that the three differ: 5 ints are 20 bytes, in a
// 32-byte slot, of which 24 are not trailer.
int *make_ints(int nb_elems)
{
    return malloc(nb_elems * sizeof(int));
}

void resize_ints(int *arr, int nb_elems)
{
    hrealloc(arr, nb_elems * sizeof(int));
}

// The same pointer back, for a fresh proxy: a proxy measures the array once, when
// it is made.
int *same_ints(int *arr)
{
    return arr;
}


// An array that compaction moves. Alaska's periodic barrier compacts every
// sized page: live objects slide left into free slots, and each handle is
// pointed at its object's new place. liballocs must still answer for the object
// afterwards, with its element type and its requested length.
//
// Several arrays of one size class are made, filling a page in turn, and all
// but the one at the highest address are freed, so that one has free slots to
// its left and the next compaction moves it. 45 ints are 180 bytes, in a
// 192-byte slot of which 184 are not trailer: a length taken from the slot
// would be 46.
#define NB_MOVERS 8
#define MOVER_LEN 45

extern void alaska_hfree_now(void *ptr);

int *make_mover(void)
{
    int *arrs[NB_MOVERS];
    int keep = 0;
    for (int i = 0; i < NB_MOVERS; i++)
    {
        arrs[i] = malloc(MOVER_LEN * sizeof(int));
        for (int j = 0; j < MOVER_LEN; j++) arrs[i][j] = j + 1;
        if ((unsigned long) alaska_translate(arrs[i])
                > (unsigned long) alaska_translate(arrs[keep]))
            keep = i;
    }
    // A real free now: hfree() leaves an object still counted to the collector.
    for (int i = 0; i < NB_MOVERS; i++)
        if (i != keep) alaska_hfree_now(arrs[i]);
    return arrs[keep];
}

unsigned long ints_addr(int *arr)
{
    return (unsigned long) alaska_translate(arr);
}


// A struct of structs, moved: a proxy of a field, made before the move, must
// follow the object to its new backing.
struct line { struct point a, b; };

struct line *make_line(int ax, int ay, int bx, int by)
{
    struct line *l = malloc(sizeof *l);
    l->a.x = ax;
    l->a.y = ay;
    l->b.x = bx;
    l->b.y = by;
    return l;
}

// Moved, not grown past one line: a proxy's length is its allocation's.
void relocate_line(struct line *l)
{
    hrealloc(l, sizeof *l + 1);
}

int sum_point(struct point p)
{
    return p.x + p.y;
}

int sum_line(struct line l)
{
    return sum_point(l.a) + sum_point(l.b);
}

// Python functions called with a handle, if this Alaska can pass them one.
extern void alaska_add_handle_callee(void *fn) __attribute__((weak));

int passes_handles(void)
{
    return alaska_add_handle_callee != 0;
}

void call_with(struct line *l, void (*cb)(struct line *))
{
    cb(l);
}
