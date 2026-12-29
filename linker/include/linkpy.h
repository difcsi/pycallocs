#ifndef LINKPY_H
#define LINKPY_H

#ifdef __cplusplus
extern "C" {
#endif

/* Give back a function pointer that a function written in Python returned. Call
 * it once, when done with the pointer; NULL is ignored. */
void linkpy_release(void (*fn)(void));
#define linkpy_release(fn) linkpy_release((void (*)(void)) (fn))

#ifdef __cplusplus
}
#endif

#endif
