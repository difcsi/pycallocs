#include <stddef.h>
#include "linkpy.h"

/* As ASGI's messages: a dict whose keys are the members, those that point to const are optional. */
struct part { const unsigned char *data; linkpy_len len; };
struct pair { struct part _0; struct part _1; };
struct pairs { const struct pair *items; size_t len; };
struct message {
    linkpy_str type;
    const int *status;
    const struct pairs *headers;
    const struct part *body;
    const _Bool *more_body;
    const char *text;
    linkpy_object extra;
};
struct text { unsigned char *data; size_t len; };
struct sender { struct text (*fn)(void *self, struct message m); void *self; };
struct point { int x; int y; };
struct mover { int (*fn)(void *self, struct point p, linkpy_object last); void *self; };

extern int poke(linkpy_object f);
extern int run(struct sender send, struct mover move);
