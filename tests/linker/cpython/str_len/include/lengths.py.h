#include <stddef.h>
#include "linkpy.h"
/* What repr() says of an argument, or the error tag. */
struct reply {
    enum { REPLY_ERROR, REPLY_BYTES } kind;
    union { struct { unsigned char *data; linkpy_len len; } bytes; } u;
};

struct point { int x; int y; };
struct entry { linkpy_str key; linkpy_str value; };
struct table { const struct entry *items; linkpy_dict_len len; };
struct names { const linkpy_str *items; size_t len; };

/* Lengths among members. */
struct line {
    int number;
    const linkpy_latin1 *text;
    linkpy_len text_len;
    const struct point *points;
    linkpy_len points_len;
    double weight;
};

/* Lengths among parameters. */
struct sink   { void (*write)(void *self, const unsigned char *data, linkpy_len len); void *self; };
struct joiner { linkpy_str (*join)(void *self, const linkpy_latin1 *a, linkpy_len a_len, int n, const linkpy_latin1 *b, linkpy_len b_len); void *self; };
struct adder  { int (*add)(void *self, const struct point *points, linkpy_len len, const int *more); void *self; };
struct taker  { double (*take)(void *self, struct line line); void *self; };
struct maker  { struct line (*make)(void *self, linkpy_str text); void *self; };

/* Text in UTF-8. */
struct utf8 { const linkpy_utf8 *data; size_t len; };
struct wide {
    enum { WIDE_ERROR, WIDE_KEPT, WIDE_BYTES } kind;
    union { struct { const linkpy_utf8 *data; linkpy_len len; } kept; struct { unsigned char *data; size_t len; } bytes; } u;
};
struct wide_copy { enum { COPY_ERROR, COPY } kind; union { struct { linkpy_utf8 *data; size_t len; } copy; } u; };
struct wide_sink { struct utf8 (*write)(void *self, const linkpy_utf8 *text, linkpy_len len); void *self; };

extern struct reply show(linkpy_str text);
struct two { struct utf8 text; const linkpy_utf8 *more; linkpy_len more_len; };
extern struct reply show_utf8(struct two two);
extern struct wide wide(int which);
extern struct wide_copy wide_copy(int which);
extern struct reply use_utf8(struct wide_sink s);
extern struct reply show_table(struct table t);
extern struct reply show_names(struct names n);
extern struct reply show_line(struct line l);
extern struct reply use(struct sink s, struct joiner j, struct adder a, struct taker t, struct maker m);
extern struct reply misuse(struct sink s, struct joiner j, struct adder a, struct taker t);
