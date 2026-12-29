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
typedef struct reply pairs(int first, const unsigned char *data, linkpy_len len, const struct inner *inners, linkpy_len count, int last);
typedef struct reply one_value(const struct value *v);
typedef void change(struct point *p);
typedef long plain(const struct point *p);
typedef struct function make(void);
typedef linkpy_object thing(void);
typedef struct reply after(void);
typedef long blocks(void);
