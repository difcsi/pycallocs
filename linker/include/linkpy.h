#ifndef LINKPY_H
#define LINKPY_H

#include <stddef.h>

/* Text in Latin-1: a struct of a linkpy_latin1 * and a length is a str in Python;
 * char * is UTF-8. */
typedef char linkpy_latin1;

/* The length of a dict: a struct of a pointer to structs of key and value, and
 * this. With any other integer it is a list. */
typedef size_t linkpy_dict_len;

/* Any Python object, which C can only compare with NULL: None, or left out. */
typedef struct linkpy_object *linkpy_object;

#ifdef __cplusplus
extern "C" {
#endif

/* Give back a function pointer or linkpy_object that a function written in Python
 * returned, or what linkpy_cast made. Call it once for each, when done with it;
 * NULL is ignored. */
void linkpy_release(void (*fn)(void));
#define linkpy_release(fn) linkpy_release((void (*)(void)) (fn))

/* In a function called from Python: once it returns, raise RuntimeError(message)
 * there instead of using its result. */
void linkpy_raise(const char *message);

#ifdef __cplusplus
}
#endif

#endif
