#ifndef SERVER_PY_H
#define SERVER_PY_H
#include <stddef.h>
#include "linkpy_dlfcn.h"

typedef int of_two(int a, int b);
typedef int count(void);
typedef linkpy_object make(void);
typedef linkpy_object step(void);
typedef void insert(int index, const char *item);

struct answer { enum { NO_ANSWER, NUMBER, NOTHING } kind; union { int number; } u; };
typedef struct answer try_two(int a, int b);

struct text    { const linkpy_latin1 *data; size_t len; };
struct item    { struct text key; struct text value; };
struct environ { const struct item *items; linkpy_dict_len len; };
struct start   { void (*fn)(void *self, struct text status); void *self; };
struct chunk   { enum { CHUNK_ERROR, CHUNK_DATA, CHUNK_END } kind; union { struct { unsigned char *data; size_t len; } data; } u; };
struct reply   { enum { REPLY_ERROR, REPLY_BODY } kind; union { struct chunk (*next)(void); } u; };
typedef struct reply handler(struct environ environ, struct start start);

struct any         { enum { ANY_ERROR, ANY_TEXT, ANY_OBJECT } kind; union { struct text text; linkpy_object object; } u; };
struct any_item    { struct text key; struct any value; };
struct any_items   { const struct any_item *items; linkpy_dict_len len; };
typedef int check_all(struct any_items all);
typedef int is_items(linkpy_object object);
struct visitor     { linkpy_object (*fn)(void *self, linkpy_object object); void *self; };
typedef int visit(struct visitor visitor);

/* server.py, for what the test looks at from outside. */
extern int refs(void);
extern void replace_f(int with_other);
/* The bodies closed, and a hundred for each time web.close() was called. */
extern int closed(void);

#endif
