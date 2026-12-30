#include "linkpy_dlfcn.h"

/* State of C's that lives as long as Python has one of the functions. */
struct ask { long (*fn)(void *self); linkpy_self self; };
struct add { long (*fn)(void *self, long n); linkpy_self self; };
struct both { long (*ask)(void *self); long (*add)(void *self, long n); linkpy_self self; };

struct reply { enum { FAILED, NUMBER } kind; union { long number; } u; };

extern struct reply keep(struct ask a, struct add b, struct both both, int which);
extern struct reply kept(void);
extern struct reply drop(int in_thread);
extern struct reply drops(struct ask a);
extern struct reply same(struct both a, struct both b);

/* For linkpy_cast: a state in what C passes, and in a struct in it. */
struct named { linkpy_str name; struct add add; };
typedef struct reply keep_more(struct ask a, struct named b);
typedef struct reply ask_all(void);
