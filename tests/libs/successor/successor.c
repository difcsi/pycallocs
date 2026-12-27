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
