#ifndef APP_PY_H
#define APP_PY_H
#include "linkpy_dlfcn.h"

struct counter {
    int (*add)(int n);
    int (*value)(void);
    linkpy_object (*twin)(void);
};
typedef struct counter *new_counter(int start);
struct chain { struct chain *(*next)(void); int (*value)(void); };
typedef struct chain *new_chain(int start);

/* The methods of the class, which take the object. */
struct counter_class {
    int (*add)(linkpy_object self, int n);
    int (*value)(linkpy_object self);
};

extern struct counter counter;
extern struct counter_class Counter;
extern struct counter incomplete;
extern new_counter make;
extern new_counter make_incomplete;
extern new_counter make_wrong;
extern new_counter make_raising;
extern new_counter same;
extern new_chain make_chain;

typedef int about(linkpy_object object);
extern about is_counter;
extern about is_add;
typedef int number(void);
extern number alive;
extern number refs;
typedef void replace(void);
extern replace replace_counter;
struct words { int (*delete)(int n); int (*throw)(void); };
typedef const struct words *new_words(void);
extern const struct words words;
extern new_words make_words;
struct hook { void (*fn)(void *self); void *self; };
typedef void set_hook(struct hook hook);
extern set_hook hook_adds;
extern struct counter hooked;

#endif
