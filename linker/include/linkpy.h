#ifndef LINKPY_H
#define LINKPY_H

#include <stddef.h>

/* Text in Latin-1: a struct of a linkpy_latin1 * and a length is a str in Python;
 * char * is UTF-8. */
typedef char linkpy_latin1;

/* Text in UTF-8, in the same way. To Python, bytes that are none become U+FFFD. */
typedef char linkpy_utf8;

/* The standard way to store Latin-1. */
typedef struct linkpy_str { const linkpy_latin1 *data; size_t len; } linkpy_str;

/* The length of the pointer right before it, among members or parameters: the two are
 * one value in Python, as a struct of them would be. */
typedef size_t linkpy_len;

/* The length of a dict: a struct of a pointer to structs of key and value, and
 * this. With any other integer it is a list. */
typedef size_t linkpy_dict_len;

/* As the last member of a struct of functions, in place of its void *self: Python holds
 * the block of the heap that it points to as long as it has one of the functions, so C may
 * free() it as soon as it is done with it. For programs that run under liballocs. */
typedef void *linkpy_self;

/* Any Python object, which C can only compare with NULL: None, or left out. */
typedef struct linkpy_any *linkpy_object;

/* As Alaska's ALASKA_TAKES_HANDLES: C that it compiled passes its handles as they are. */
#ifndef LINKPY_TAKES_HANDLES
#define LINKPY_TAKES_HANDLES __attribute__((section(".text.alaska.takes_handles")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Give back a function pointer, linkpy_object or const data that a function written in
 * Python returned, or what linkpy_cast made. Call it once for each, when done with it;
 * NULL is ignored. A linkpy_object released in a function called from Python can still be
 * the result of that function. (Data that is not const is a copy, for free().) */
void linkpy_release(void (*fn)(void)) LINKPY_TAKES_HANDLES;
#define linkpy_release(fn) linkpy_release((void (*)(void)) (fn))

/* In a function called from Python: once it returns, raise RuntimeError(message)
 * there instead of using its result. */
void linkpy_raise(const char *message);

#ifdef __cplusplus
}
#endif

#endif
