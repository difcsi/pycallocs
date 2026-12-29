// Fixture for the copied_handles test: what refers to an Alaska object is counted,
// and the count goes with it: structs copied by Python or Lua, and slots of C
// objects that move.
//
// Hard-depends on the Alaska runtime, as relocate does; no system headers.

extern void *malloc(__SIZE_TYPE__ sz);
extern void free(void *ptr);
#ifdef ALASKA_PREFIXED_NAMES
#define hrealloc alaska_hrealloc
#endif
extern void *hrealloc(void *handle, __SIZE_TYPE__ sz);
extern void *alaska_translate(void *ptr);
extern void *alaska_object_base(void *backing);
extern unsigned long alaska_collect_cycles(void) __attribute__((weak));
extern unsigned long alaska_get_refcount(void *ptr);

struct node { int value; int pad; };
struct holder { struct node *p; int x; };

struct node *make_node(int v) { struct node *n = malloc(sizeof *n); n->value = v; return n; }
struct holder *make_holder(struct node *n) { struct holder *h = malloc(sizeof *h); h->p = n; h->x = 5; return h; }
struct holder by_value(struct holder *h) { return *h; }
unsigned long raw(struct node *n) { return (unsigned long) alaska_translate(n); }
int count_in(struct holder *h) { return (int) alaska_get_refcount(h->p); }
_Bool live(unsigned long a) { return alaska_object_base((void *) a) == (void *) a; }
_Bool has_collector(void) { return &alaska_collect_cycles != 0; }
void collect(void) { alaska_collect_cycles(); }

struct nest { int y; struct holder h; };
struct nest *make_nest(void) { struct nest *n = malloc(sizeof *n); n->h.p = 0; return n; }

struct big { int v[30000]; };
struct bigholder { struct big *p; };
static struct bigholder *bh;
struct big *make_big(void) { struct big *b = malloc(sizeof *b); b->v[0] = 9; return b; }
unsigned long raw_big(struct big *b) { return (unsigned long) alaska_translate(b); }
void hold_big(struct big *b) { bh = malloc(sizeof *bh); bh->p = b; }
unsigned long slot_at(void) { return (unsigned long) alaska_translate(bh); }
void move_holder(void) { hrealloc(bh, 1024); }
void let_go(void) { bh->p = 0; }
void free_big(struct big *b) { free(b); }
void drop(struct holder *h) { h->p = 0; }
