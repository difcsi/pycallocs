#ifndef SS_POINTER_SLOTS_H
#define SS_POINTER_SLOTS_H

/* Whether a uniqtype has a pointer at an offset, or anywhere. For walking a
 * region word by word, which meets each slot once where a walk of the type meets
 * one that members of a union share several times. */

#include <stdbool.h>
#include <liballocs.h>

static inline bool ss_type_pointer_at(const struct uniqtype *t, unsigned long off)
{
    if (UNIQTYPE_IS_POINTER_TYPE(t)) return off == 0;
    if (UNIQTYPE_IS_ARRAY_TYPE(t))
    {
        const struct uniqtype *et = UNIQTYPE_ARRAY_ELEMENT_TYPE(t);
        unsigned long esz = et ? UNIQTYPE_SIZE_IN_BYTES(et) : 0;
        if (!esz || (UNIQTYPE_HAS_KNOWN_LENGTH(t) && off / esz >= UNIQTYPE_ARRAY_LENGTH(t))) return false;
        return ss_type_pointer_at(et, off % esz);
    }
    if (UNIQTYPE_IS_COMPOSITE_TYPE(t))
        for (unsigned i = 0; i < UNIQTYPE_COMPOSITE_MEMBER_COUNT(t); ++i)
        {
            const struct uniqtype *mt = t->related[i].un.memb.ptr;
            unsigned long moff = t->related[i].un.memb.off;
            if (off >= moff && off - moff < UNIQTYPE_SIZE_IN_BYTES(mt) && ss_type_pointer_at(mt, off - moff))
                return true;
        }
    return false;
}

static inline bool ss_type_has_pointer(const struct uniqtype *t)
{
    if (UNIQTYPE_IS_POINTER_TYPE(t)) return true;
    if (UNIQTYPE_IS_ARRAY_TYPE(t))
        return UNIQTYPE_ARRAY_ELEMENT_TYPE(t) && ss_type_has_pointer(UNIQTYPE_ARRAY_ELEMENT_TYPE(t));
    if (UNIQTYPE_IS_COMPOSITE_TYPE(t))
        for (unsigned i = 0; i < UNIQTYPE_COMPOSITE_MEMBER_COUNT(t); ++i)
            if (ss_type_has_pointer(t->related[i].un.memb.ptr)) return true;
    return false;
}

#endif
