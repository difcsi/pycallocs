/* Calls lib.so's functions through libffi, with the ffi_types built from
 * their liballocs uniqtypes (ffi_type_for_uniqtype): an array member must be
 * described by its elements, or libffi passes struct f2 in the wrong
 * registers. */

#undef NDEBUG /* the asserts are the test, in any build type */
#include <assert.h>
#include <stdio.h>

#include <ffi.h>
#include <liballocs.h>

#include "ffitypes.h"

struct c8 { char c[8]; };
struct f2 { float v[2]; };

int sum_c8(struct c8 s);
float sum_f2(struct f2 s);

/* fn(arg) -> *ret, typed by fn's uniqtype: related[0] is the return type,
 * related[1] the first parameter. */
static void call(void *fn, void *ret, void *arg)
{
    struct uniqtype *t = __liballocs_get_alloc_type(fn);
    assert(t);
    ffi_type *rtype = ffi_type_for_uniqtype(t->related[0].un.t.ptr);
    ffi_type *atypes[] = { ffi_type_for_uniqtype(t->related[1].un.t.ptr) };
    assert(rtype && atypes[0]);
    ffi_cif cif;
    ffi_status st = ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 1, rtype, atypes);
    assert(st == FFI_OK);
    void *args[] = { arg };
    ffi_call(&cif, FFI_FN(fn), ret, args);
    free_ffi_type(atypes[0]);
}

int main(void)
{
    struct c8 c = { { 1, 2, 3, 4, 5, 6, 7, 8 } };
    struct f2 f = { { 1.5f, 2.0f } };
    ffi_arg sum; /* libffi widens integral returns to ffi_arg */
    float fsum;
    call((void *) sum_c8, &sum, &c);
    call((void *) sum_f2, &fsum, &f);
    if ((int) sum != 36 || fsum != 3.5f)
        fprintf(stderr, "sum %d, fsum %g\n", (int) sum, fsum);
    assert((int) sum == 36);
    assert(fsum == 3.5f);
    printf("ok\n");
    return 0;
}
