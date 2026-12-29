#include <stddef.h>
#include "linkpy.h"
/* What repr() says of an argument, or the error tag. */
struct reply {
    enum { REPLY_ERROR, REPLY_BYTES } kind;
    union { struct { unsigned char *data; size_t len; } bytes; } u;
};

struct text    { const linkpy_latin1 *data; size_t len; };
struct bytes   { const unsigned char *data; int len; };
struct counted { const char *s; int n; };
struct point   { int x; int y; };
struct points  { const struct point *items; int len; };
struct shape   { struct text name; struct points points; };
struct shapes  { const struct shape *items; size_t len; };
struct score   { int key; double value; };
struct scores  { const struct score *items; linkpy_dict_len len; };
struct odd     { struct points key; int value; };
struct odds    { const struct odd *items; linkpy_dict_len len; };

struct entry;
struct table   { const struct entry *items; linkpy_dict_len len; };
struct value {
    enum { VALUE_ERROR, VALUE_TEXT, VALUE_INT, VALUE_LONG, VALUE_TABLE, VALUE_NONE } kind;
    union { struct text text; int i; long l; struct table table; } u;
};
struct entry   { struct text key; struct value value; };

extern struct reply show_text(struct text t);
extern struct reply show_bytes(struct bytes b, struct counted c);
extern struct reply show_shapes(struct shapes s);
extern struct reply show_scores(struct scores s);
extern struct reply show_odds(struct odds o);
extern struct reply show_value(struct value v);
extern struct reply show_table(struct table t);
extern struct reply change_table(struct table t);

struct shower {
    enum { SHOWER_ERROR, SHOWER_FN } kind;
    union { struct reply (*show)(struct table t, struct points p); } u;
};
extern struct shower get_shower(void);

struct given        { unsigned char *data; size_t len; };
struct given_points { struct point *items; int len; };
struct given_list   { struct given *items; size_t len; };
struct maker  { struct value (*fn)(void *self, int which); void *self; };
struct texter { struct text (*fn)(void *self, int which); void *self; };
struct giver  { struct given (*fn)(void *self, int which); void *self; };
struct lister { struct given_list (*fn)(void *self, int which); void *self; };
struct pointer { struct given_points (*fn)(void *self, int which); void *self; };
extern int results(struct maker maker, struct texter texter, struct giver giver, struct lister lister,
                   struct pointer pointer);
extern int many(struct giver giver, struct lister lister);
extern long blocks(void);
