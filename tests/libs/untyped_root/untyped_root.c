extern void *malloc(__SIZE_TYPE__ sz);
extern char *strdup(const char *s);
struct pair { int a; int b; };
static void **buf;
// Keeps p in a fresh untyped block; returns a void * into the block.
void *keep(struct pair *p) { buf = (void **) strdup("0123456789abcdefghijklmnopqrstu"); buf[0] = p; return buf + 1; }
// Replaces the kept pointer.
void store(struct pair *p) { buf[0] = p; }
// Reads the kept pair after a same-size malloc, which reuses and overwrites the pair's memory if it was freed.
int kept_a(void) { struct pair *q = malloc(sizeof *q); q->a = 7; q->b = 7; return ((struct pair *) buf[0])->a; }
