// Fixture for the proxy_successor tests: a proxy made for an object while the
// object's previous proxy awaits finalization must keep the object alive.
// No system headers, so that the Alaska backend can build it too.

extern void *malloc(__SIZE_TYPE__ sz);
extern void free(void *ptr);

struct cell { int value; };

// C's own reference, kept as an integer: no tracked pointer slot keeps a proxy
// alive.
static unsigned long kept;

struct cell *make_cell(int value)
{
    struct cell *c = malloc(sizeof *c);
    c->value = value;
    kept = (unsigned long) c;
    return c;
}

struct cell *kept_cell(void)
{
    return (struct cell *) kept;
}

// C drops its reference. Returns whether the memory was freed: a malloc of the
// same size right after gets it back, and overwrites it.
int free_kept(void)
{
    free((void *) kept);
    struct cell *c = malloc(sizeof *c);
    c->value = 7;
    return (unsigned long) c == kept;
}

// A dead proxy's late finalizer must not touch an allocation that now covers
// its address: big neighbours x and p (above tcache and fastbin sizes), p
// directly above x, a guard directly below x so that no free chunk merges
// with it, and one allocated after p against the top chunk (not checked to be
// adjacent).
struct big { int value; char pad[2044]; };
struct cover { int value; char pad[2 * sizeof (struct big) - sizeof (int)]; };

static struct big *x;
static struct cover *n;
static struct big *guard_lo, *guard_hi;

static _Bool adjacent(struct big *lo, struct big *hi)
{
    unsigned long gap = (unsigned long) hi - (unsigned long) lo;
    return gap > sizeof *lo && gap <= sizeof *lo + 64;
}

struct big *make_neighbours(void)
{
    for (int tries = 0; tries < 16; ++tries)  // misses stay allocated
    {
        guard_lo = malloc(sizeof *guard_lo);
        struct big *lo = malloc(sizeof *lo);
        struct big *hi = malloc(sizeof *hi);
        guard_hi = malloc(sizeof *guard_hi);
        if (adjacent(guard_lo, lo) && adjacent(lo, hi))
        {
            x = lo;
            hi->value = 42;
            kept = (unsigned long) hi;
            return hi;
        }
    }
    return 0;
}

struct big *kept_big(void)
{
    return (struct big *) kept;
}

// One call, so that nothing of Lua's runs between the frees and the malloc.
struct cover *cover(void)
{
    free((void *) kept);
    free(x);
    n = malloc(sizeof *n);
    return n;
}

// Whether the cover contains p's old address at a non-zero offset.
_Bool covers(void)
{
    return kept > (unsigned long) n && kept < (unsigned long) n + sizeof *n;
}

void free_cover(void)
{
    free(n);
}

void scribble(void)
{
    struct cover *c = malloc(sizeof *c);
    c->value = 7;
}

// Whether objects are Alaska handles, which the cover case is not about.
_Bool handles(void)
{
    void *q = malloc(1);
    _Bool h = (long) q < 0;
    free(q);
    return h;
}

// Whether a held block's free has happened: C frees it while a proxy holds it,
// and glibc's free writes its links over the first two words when it goes.
struct canary { unsigned long word[4]; };

static struct canary *canary;

struct canary *make_canary(void)
{
    canary = malloc(sizeof *canary);
    for (int i = 0; i < 4; ++i)
        canary->word[i] = 0x5e5e5e5e5e5e5e5eul;
    return canary;
}

void free_canary(void)
{
    free(canary);
}

_Bool canary_freed(void)
{
    return canary->word[0] != 0x5e5e5e5e5e5e5e5eul
        || canary->word[1] != 0x5e5e5e5e5e5e5e5eul;
}
