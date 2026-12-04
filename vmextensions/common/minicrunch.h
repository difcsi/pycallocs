#ifndef VMEXT_MINICRUNCH_H
#define VMEXT_MINICRUNCH_H

#include <liballocs.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned long base;
    unsigned size;
} Bounds;
/* Bounds of obj, viewed as a t, from a liballocs query on obj. */
Bounds __fetch_bounds_internal(const void *obj, const struct uniqtype *t);
/* The same from an answer the caller already has: what a successful
 * __liballocs_get_alloc_info on obj returned for the allocation's start, size
 * and type. __fetch_bounds_internal is its query followed by this. */
Bounds __fetch_bounds_from_info(const void *obj, const struct uniqtype *t,
                                const void *alloc_start, unsigned long alloc_size_bytes,
                                struct uniqtype *alloc_uniqtype);

#ifdef __cplusplus
}
#endif

#endif /* VMEXT_MINICRUNCH_H */
