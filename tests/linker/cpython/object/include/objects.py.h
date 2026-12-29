#include <stddef.h>
#include <sys/types.h>
#include "linkpy.h"
struct wsgi_data { unsigned char *data; size_t len; };
struct wsgi_lines { struct wsgi_data *items; size_t len; };
struct wsgi_line {
    enum { LINE_ERROR, LINE_DATA, LINE_END } kind;
    union { struct wsgi_data data; } u;
};
struct wsgi_input {
    struct wsgi_data  (*read)(void *self, const ssize_t *size);
    struct wsgi_data  (*readline)(void *self, const ssize_t *size);
    struct wsgi_lines (*readlines)(void *self, linkpy_object hint);
    struct wsgi_line  (*next)(void *self);
    void *self;
};

struct counter {
    int (*next)(void *self, int step, const _Bool *twice, const double *factor);
    void (*reset)(void *self);
    void *self;
};
struct maker { struct counter (*fn)(void *self); void *self; };

struct word { enum { WORD_ERROR, WORD_TEXT, WORD_END } kind; union { const char *text; } u; };
struct words { struct word (*next)(void *self); void (*rewind)(void *self); void *self; };

struct name { const linkpy_latin1 *data; size_t len; };
struct entry { struct name key; struct counter value; };
struct counters { const struct entry *items; linkpy_dict_len len; };

struct answer { enum { ANSWER_ERROR, ANSWER_INT } kind; union { int i; } u; };
extern struct answer run(int which, struct wsgi_input input, struct counters counters, struct maker maker,
                         struct words words);
extern struct answer later(void);
