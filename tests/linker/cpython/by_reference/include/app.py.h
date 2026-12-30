#include "linkpy_dlfcn.h"

enum color { RED, GREEN = 7 };
struct inner { short a; long b; };
struct point {
    int x;
    double y;
    float f;
    unsigned char small;
    char c;
    _Bool on;
    unsigned long big;
    char name[4];
    const char *label;
    enum color color;
    struct inner in;
    const struct point *next;
    const unsigned char *body;
    linkpy_len len;
    struct inner *inners;
    linkpy_len count;
};

struct call_back { long (*fn)(void *self, long n); void *self; };
struct input { linkpy_str (*name)(void *self); long (*add)(void *self, long n); void *self; };
struct version { int _0; linkpy_str _1; };
struct value {
    enum { V_ERROR, V_TEXT, V_NUMBER, V_VERSION, V_OBJECT, V_CALL, V_INPUT, V_POINT, V_NONE } kind;
    union {
        linkpy_str text;
        long number;
        struct version version;
        linkpy_object object;
        struct call_back call;
        struct input input;
        struct point *point;
    } u;
};
struct item { linkpy_str key; struct value value; };
struct environ { const struct item *items; linkpy_dict_len len; };

struct reply { enum { FAILED, NUMBER } kind; union { long number; } u; };
struct function { enum { NO_FUNCTION, FUNCTION } kind; union { struct reply (*fn)(struct point *p, const unsigned char *data, linkpy_len len); } u; };

typedef struct reply show(const struct environ *environ, struct point *p);
typedef struct reply read_point(struct point *p);
extern read_point typed_point;
struct point_reader { read_point *read; };
extern struct point_reader point_reader;
typedef struct reply pairs(int first, const unsigned char *data, linkpy_len len, const struct inner *inners, linkpy_len count, int last);
typedef struct reply one_value(const struct value *v);
typedef void change(struct point *p);
typedef long plain(const struct point *p);
typedef struct function make(void);
typedef linkpy_object thing(void);
typedef struct reply after(void);
typedef long blocks(void);

struct lines { unsigned char **items; size_t len; };
struct line { enum { NO_LINE, LINE, LAST_LINE } kind; union { unsigned char *line; } u; };
struct reader {
    unsigned char *(*read)(void *self, const long *size);
    struct lines (*lines)(void *self, long n);
    struct line (*next)(void *self);
    void *self;
};
struct writer { long (*fn)(void *self, linkpy_str status, const unsigned char *data, linkpy_len len, const char *name); void *self; };
struct piece { enum { NO_PIECE, PIECE, LAST_PIECE } kind; union { struct { const unsigned char *data; size_t len; } data; } u; };
struct answer {
    enum { NO_ANSWER, BODY, PIECES } kind;
    union { struct { const unsigned char *data; linkpy_len len; } body; struct piece (*next)(void); } u;
};
struct copied { enum { NO_COPY, COPY } kind; union { struct { unsigned char *data; size_t len; } copy; } u; };
struct status { enum { NO_STATUS, STATUS } kind; union { linkpy_str text; } u; };

typedef struct reply bodies(const struct reader *r);
typedef struct reply writes(const struct reader *r, const struct writer *w, const struct environ *environ);
typedef struct answer echo(const struct reader *r);
typedef struct copied echo_copy(const struct reader *r);
typedef struct status status_of(const struct environ *environ, int which);

/* By value, in the same program. */
struct texts { const linkpy_str *items; size_t len; };
struct sized { unsigned char *data; size_t len; };
struct sizeds { struct sized *items; size_t len; };
struct giver { struct sized (*read)(void *self, long size); struct sizeds (*lines)(void *self, long n, long size); void *self; };
typedef struct reply by_value(struct giver g, struct texts t, long size);

typedef struct reply steady(const struct environ *environ, struct point *p, struct texts t, const unsigned char *data, linkpy_len len, const char *name, int n);
typedef struct reply in_thread(const struct reader *r, const struct writer *w, int n);

/* Lengths of other sizes, a tuple that could be a list, and const above other structs. */
struct int_bytes { const unsigned char *data; int len; };
struct byte_text { const linkpy_latin1 *data; unsigned char len; };
struct short_inners { struct inner *items; short len; };
struct lengths { struct int_bytes body; struct byte_text text; struct short_inners inners; };
struct pointer_and_number { struct inner *_0; int _1; };
struct tagged_inner { enum { NO_INNER, INNER } kind; union { struct inner in; } u; };
struct pair { int _0; struct inner _1; };
typedef struct reply lengths(const struct lengths *l);
typedef struct reply tuples(const struct pointer_and_number *p);
typedef struct reply constants(const struct tagged_inner *t, const struct pair *p, struct tagged_inner *other);

struct status_caller { struct reply (*fn)(void *self, linkpy_object environ); void *self; };
typedef struct status give_text(linkpy_object environ);
typedef struct reply calls_back(const struct environ *environ, struct status_caller c);

/* Text in UTF-8, lent; and what C is given of it. */
struct utf8 { const linkpy_utf8 *data; size_t len; };
struct wide { struct utf8 text; linkpy_str latin; };
struct wide_text { enum { NO_WIDE, WIDE } kind; union { struct utf8 text; } u; };
struct wide_taker { long (*utf8)(void *self, const linkpy_utf8 *text, linkpy_len len); long (*latin1)(void *self, const linkpy_latin1 *text, linkpy_len len); void *self; };
typedef struct wide_text wide(const struct wide *w, struct wide_taker t, int which);

struct buffer { unsigned char *data; int n; int m; };
extern int take(struct buffer b);

/* What C lent, as an argument of a C function: a dict for a struct, a list for an array. */
struct taken { linkpy_str text; const long *number; const long *missing; };
struct const_inners { const struct inner *items; size_t len; };
struct taker { long (*fn)(void *self, struct taken t, struct const_inners inners); void *self; };
typedef struct reply echoes(const struct environ *environ, const struct lengths *l, struct taker t);
