#ifndef LINKPY_UQSTUB_H
#define LINKPY_UQSTUB_H

/* What a uniqtype-mode stub library and its callee runtime share. Each stub
 * function jumps through its slot; the runtime's linkpy_uq_bind, called from
 * the generated init file's constructor, fills every slot with a libffi
 * closure typed by the stub function's liballocs uniqtype. */

#ifdef __cplusplus
extern "C" {
#endif

struct linkpy_uq_fn
{
    const char *name;   /* the callee function */
    const char *module; /* its module in the callee language */
    void *fn;           /* the stub function, whose uniqtype types the call */
    void **slot;        /* where its closure goes */
};

/* Defined by each callee runtime. */
void linkpy_uq_bind(const struct linkpy_uq_fn *fns, int n);
/* Where a slot's initial lazy thunk jumps, with %r11 = the slot: the
 * runtime binds the library then (dlopen, uqcore.hpp's defer). */
void linkpy_uq_lazy(void);

/* Defined (= 1) in the generated init file: a host module asks the loaded
 * library for it to tell the uniqtype mode from the JIT's. */
extern const int linkpy_uniqtype_mode;

#ifdef __cplusplus
}
#endif

#endif /* LINKPY_UQSTUB_H */
