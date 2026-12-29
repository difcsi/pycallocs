/* Proxy identity cache, lifetime bookkeeping and the generic proxy vtable.
 * Port of src/proxy.c with the CPython-specific machinery (refcounts, cyclic
 * GC traverse/clear) replaced by registry-resident Lua tables:
 *   PROXY_CACHE - weak-valued: integer(address) -> base proxy userdata
 *   SLOT_REFS   - strong: integer(C slot address) -> proxy userdata, so a C
 *                 pointer field keeps the proxy (and thus its chunk) alive;
 *                 maintained by the liballocs GC-policy callbacks
 *   DEFER_LIST  - strong array parking proxies doomed inside a foreign call
 *   OWNERS      - strong: integer(address) -> lightuserdata of the proxy that
 *                 holds the allocation; an id, which keeps nothing alive
 * Host-C reference cycles are uncollectable in this model (Lua has no
 * traverse/clear protocol for foreign memory); see the plan for the accepted
 * v1 policy and the release() escape hatch. */

#define _GNU_SOURCE /* RTLD_DEFAULT */
#include "luaproxy.h"
#include <pointer_slots.h>

#include <assert.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

lua_State *lp_globalL = NULL;

/* As address_proxy.c. */
void __notify_ptr_write(const void **dest, const void *val);

static int lp_cache_ref = LUA_NOREF;      /* PROXY_CACHE */
static int lp_slot_refs_ref = LUA_NOREF;  /* SLOT_REFS */
static int lp_defer_list_ref = LUA_NOREF; /* DEFER_LIST */
static int lp_owner_ref = LUA_NOREF;      /* OWNERS */
static int lp_policy_id = -1;
static int lp_defer_depth = 0;

static lua_Integer addr_key(const void *p) { return (lua_Integer)(uintptr_t)p; }

static void push_cache(lua_State *L) { lua_rawgeti(L, LUA_REGISTRYINDEX, lp_cache_ref); }
static void push_slot_refs(lua_State *L) { lua_rawgeti(L, LUA_REGISTRYINDEX, lp_slot_refs_ref); }
static void push_defer_list(lua_State *L) { lua_rawgeti(L, LUA_REGISTRYINDEX, lp_defer_list_ref); }

/* Push PROXY_CACHE[addr]; true iff a live proxy was found (else nothing
 * remains pushed). Weak values may linger as dead-but-unswept entries only
 * between clearing and sweeping inside the GC; from the API view a fetched
 * value is always a valid userdata. */
static bool cache_get(lua_State *L, const void *addr)
{
    push_cache(L);
    if (lua_rawgeti(L, -1, addr_key(addr)) == LUA_TUSERDATA)
    {
        lua_remove(L, -2);
        return true;
    }
    lua_pop(L, 2);
    return false;
}

/* ---- liballocs GC-policy callbacks -------------------------------------- */
/* Fire on every tracked pointer write in policy-attached memory. They receive
 * no context, hence lp_globalL. They must not raise and must tolerate being
 * re-entered through Lua GC steps triggered by their own table stores. */

static void lp_addref(const void *target, const void **from)
{
    lua_State *L = lp_globalL;
    if (!L || !lua_checkstack(L, 4)) return;
    /* SLOT_REFS[from] = PROXY_CACHE[target].
     * Unlike the Python port we tolerate an unknown target: only registered
     * base proxies are kept alive by C slots. */
    if (!cache_get(L, target)) return;
    push_slot_refs(L);
    lua_insert(L, -2);
    lua_rawseti(L, -2, addr_key(ss_slot_key(from)));
    lua_pop(L, 1);
}

static void lp_delref(const void *target, const void **from)
{
    (void)target; /* spurious calls from inexistent locations are expected */
    lua_State *L = lp_globalL;
    if (!L || !lua_checkstack(L, 4)) return;
    from = ss_slot_key(from);
    push_slot_refs(L);
    /* Inside a foreign-call defer window, park the proxy this slot points at
     * so dropping the slot ref cannot free it mid-call: the callee may be
     * returning that very chunk (struct_global_swap). */
    if (lp_defer_depth > 0)
    {
        if (lua_rawgeti(L, -1, addr_key(from)) == LUA_TUSERDATA)
        {
            push_defer_list(L);
            lua_insert(L, -2);
            lua_rawseti(L, -2, (lua_Integer)lua_rawlen(L, -2) + 1);
        }
        lua_pop(L, 1);
    }
    lua_pushnil(L);
    lua_rawseti(L, -2, addr_key(from));
    lua_pop(L, 1);
}

void LuaProxy_BeginDeferFrees(void)
{
    ++lp_defer_depth;
}

void LuaProxy_EndDeferFrees(lua_State *L)
{
    if (--lp_defer_depth == 0)
    {
        /* Replace the defer list wholesale: any parked proxy not re-adopted
         * by the return-value wrapper loses its last strong ref here and dies
         * at the next collection. */
        lua_newtable(L);
        lua_rawseti(L, LUA_REGISTRYINDEX, lp_defer_list_ref);
    }
}

void LuaProxy_InitGCPolicy(lua_State *L)
{
    if (lp_cache_ref != LUA_NOREF) return; /* already initialised */

    if (lp_policy_id < 0)
        lp_policy_id = __liballocs_register_gc_policy(lp_addref, lp_delref);
    if (lp_policy_id < 0) /* raising is legal: the caller is the require loader */
        luaL_error(L, "liballocs has no lifetime policy left for Lua proxies: "
                "at most 3 runtimes can register one in a process");

    lua_newtable(L);                   /* PROXY_CACHE */
    lua_createtable(L, 0, 1);          /* its metatable */
    lua_pushstring(L, "v");
    lua_setfield(L, -2, "__mode");     /* weak values: cache never keeps a proxy alive */
    lua_setmetatable(L, -2);
    lp_cache_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_newtable(L);
    lp_slot_refs_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_newtable(L);
    lp_defer_list_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_newtable(L);
    lp_owner_ref = luaL_ref(L, LUA_REGISTRYINDEX);
}

/* ---- proxy userdata ----------------------------------------------------- */

LuaProxy *LuaProxy_Untyped(lua_State *L, int idx)
{
    if (lua_type(L, idx) != LUA_TUSERDATA) return NULL;
    if (!lua_getmetatable(L, idx)) return NULL;
    lua_pushstring(L, "__luaproxy_ft");
    lua_rawget(L, -2);
    bool is_proxy = lua_islightuserdata(L, -1);
    lua_pop(L, 2);
    return is_proxy ? (LuaProxy *)lua_touserdata(L, idx) : NULL;
}

/* The hold on an allocation belongs to its key's owner: the proxy registered
 * last, which may replace one awaiting finalization (whose cache entry Lua has
 * cleared) and takes over its hold. The record is cleared only by its owner's
 * release or __gc; a proxy's memory goes only after its __gc has run, so the
 * record never names a dead proxy and a stale id never matches. */

/* Makes p its key's owner; true iff the key had none (p then takes the hold). */
static bool owner_take(lua_State *L, LuaProxy *p)
{
    lua_rawgeti(L, LUA_REGISTRYINDEX, lp_owner_ref);
    bool first = lua_rawgeti(L, -1, addr_key(p->p_ptr)) == LUA_TNIL;
    lua_pop(L, 1);
    lua_pushlightuserdata(L, p);
    lua_rawseti(L, -2, addr_key(p->p_ptr));
    lua_pop(L, 1);
    return first;
}

/* True iff p owned its key; the record is then cleared (p releases the hold). */
static bool owner_drop(lua_State *L, LuaProxy *p)
{
    lua_rawgeti(L, LUA_REGISTRYINDEX, lp_owner_ref);
    bool owner = lua_rawgeti(L, -1, addr_key(p->p_ptr)) == LUA_TLIGHTUSERDATA
            && lua_touserdata(L, -1) == (void *)p;
    lua_pop(L, 1);
    if (owner)
    {
        lua_pushnil(L);
        lua_rawseti(L, -2, addr_key(p->p_ptr));
    }
    lua_pop(L, 1);
    return owner;
}

/* __gc: mirror of registration. A registered base proxy releases the lifetime
 * policy only if it is its key's owner (freeing the chunk when ours was the
 * last policy); derived proxies have nothing to do (their base is kept alive
 * via uservalue 1). The pr_registered flag decides -- the weak cache cannot, since
 * its value for a finalizable object is cleared before __gc runs. Idempotent;
 * must never raise. */
int LuaProxy_GC(lua_State *L)
{
    LuaProxy *p = (LuaProxy *)lua_touserdata(L, 1);
    if (!p || !p->p_ptr) return 0;

    if (p->pr_registered)
    {
        if (owner_drop(L, p))
        {
            if (ss_is_handle(p->p_ptr))
                ss_release_handle(p->p_ptr, lp_policy_id);
            else
                __liballocs_detach_lifetime_policy(lp_policy_id, ss_translate(p->p_ptr));
        }
        /* The weak cache entry is usually cleared already; remove it only when
         * it still maps to this very proxy (mirrors Proxy_Unregister's guard). */
        push_cache(L);
        lua_rawgeti(L, -1, addr_key(p->p_ptr));
        if (lua_rawequal(L, -1, 1))
        {
            lua_pushnil(L);
            lua_rawseti(L, -3, addr_key(p->p_ptr));
        }
        lua_pop(L, 2);
        p->pr_registered = false;
    }
    p->p_ptr = NULL;
    return 0;
}

static int luaproxy_eq(lua_State *L)
{
    LuaProxy *a = LuaProxy_Untyped(L, 1);
    LuaProxy *b = LuaProxy_Untyped(L, 2);
    lua_pushboolean(L, a && b && a->p_ptr == b->p_ptr && a->pr_type == b->pr_type);
    return 1;
}

void LuaProxy_CreateMetatable(lua_State *L, LuaForeignType *ft, const luaL_Reg *extra)
{
    char name[32];
    snprintf(name, sizeof name, "luaproxy:%p", (void *)ft);
    ft->ft_mtname = strdup(name);

    luaL_newmetatable(L, ft->ft_mtname);
    lua_pushlightuserdata(L, ft);
    lua_setfield(L, -2, "__luaproxy_ft");
    const char *tyname = UNIQTYPE_NAME(ft->ft_type);
    if (tyname)
    {
        lua_pushstring(L, tyname);
        lua_setfield(L, -2, "__name");
    }
    lua_pushcfunction(L, LuaProxy_GC);
    lua_setfield(L, -2, "__gc");
    lua_pushcfunction(L, luaproxy_eq);
    lua_setfield(L, -2, "__eq");
    for (; extra && extra->name; ++extra)
    {
        lua_pushcfunction(L, extra->func);
        lua_setfield(L, -2, extra->name);
    }
    lua_pop(L, 1);
}

LuaProxy *LuaProxy_PushNew(lua_State *L, void *addr, LuaForeignType *ft)
{
    LuaProxy *p = (LuaProxy *)lua_newuserdatauv(L, sizeof(LuaProxy), 1);
    p->p_ptr = addr;
    p->pr_type = ft;
    p->ap_length = 0;
    p->ap_follows_alloc = false;
    p->pr_registered = false;
    p->pr_untyped = false;
    luaL_setmetatable(L, ft->ft_mtname);
    return p;
}

/* Registers the proxy at proxy_idx, at its allocation's base. */
static void register_base(lua_State *L, int proxy_idx)
{
    proxy_idx = lua_absindex(L, proxy_idx);
    LuaProxy *p = (LuaProxy *)lua_touserdata(L, proxy_idx);
    assert(p && p->p_ptr);

    bool first = owner_take(L, p);
    p->pr_registered = true;
    p->pr_untyped = false;

    /* Lua's interest in the pointee: the liballocs lifetime policy (whose
     * callbacks maintain SLOT_REFS on tracked pointer writes), with what more
     * an Alaska handle needs (ss_hold_handle). */
    if (first)
    {
        if (ss_is_handle(p->p_ptr))
            ss_hold_handle(p->p_ptr, lp_policy_id);
        else
            __liballocs_attach_lifetime_policy(lp_policy_id, ss_translate(p->p_ptr));
    }

    push_cache(L);
    lua_pushvalue(L, proxy_idx);
    lua_rawseti(L, -2, addr_key(p->p_ptr));
    lua_pop(L, 1);
}

void LuaProxy_Register(lua_State *L, int proxy_idx)
{
    /* Only an allocation's base proxy holds it: one per allocation, at its
     * base. Memory without lifetime inserts (a closure's trampoline) is not
     * checked. */
    LuaProxy *p = (LuaProxy *)lua_touserdata(L, proxy_idx);
    assert(p && p->p_ptr);
    void *raw = ss_translate(p->p_ptr);
    struct allocator *allocator = NULL;
    const void *alloc_start = NULL;
    struct liballocs_err *err = __liballocs_get_alloc_info(raw, &allocator,
            &alloc_start, NULL, NULL, NULL);
    bool at_base = (err && err != &__liballocs_err_unrecognised_alloc_site)
            || !SS_ALLOCATOR_HAS_LIFETIMES(allocator) || alloc_start == raw;
    assert(at_base);
    if (at_base) register_base(L, proxy_idx);
}

static bool get_or_create_base(lua_State *L, void *addr, bool typed_only)
{
    /* ft_getfrom of the base type re-enters us; break the recursion so it
     * builds a plain unregistered proxy that we then register.
     * FIXME: a Lua memory error raised while it is set leaves it set. */
    static bool creating_base = false;
    if (creating_base) return false;

    /* An allocation liballocs has no type for has a base all the same. */
    struct allocator *allocator = NULL;
    const void *alloc_start = NULL;
    struct uniqtype *alloc_type = NULL;
    void *raw = ss_translate(addr);
    struct liballocs_err *err = __liballocs_get_alloc_info(raw, &allocator,
            &alloc_start, NULL, &alloc_type, NULL);
    if ((err && err != &__liballocs_err_unrecognised_alloc_site)
            || !SS_ALLOCATOR_HAS_LIFETIMES(allocator))
        return false;
    if (err) alloc_type = NULL;

    /* liballocs answers in raw address space; recover the base addresslike. */
    void *base = (char *)addr - ((char *)raw - (char *)alloc_start);

    if (cache_get(L, base)) return true;

    /* The base proxy is a proxy at the base: the type's own; an array of the
     * type when its reader gives none there (a pointer's follows the pointer,
     * so it is not called); a byte array that only holds when there is no
     * type with a proxy. */
    static struct uniqtype *byte_type;
    static bool byte_type_looked_up;
    if (!byte_type_looked_up)
    {
        byte_type_looked_up = true;
        byte_type = dlsym(RTLD_DEFAULT, "__uniqtype____uninterpreted_byte");
        if (!byte_type)
            fprintf(stderr, "luaproxy: liballocs has no __uniqtype____uninterpreted_byte: "
                "memory it has no type for is not kept alive by its proxies. "
                "Fix: run under a liballocs that defines it\n");
    }
    LuaForeignType *ft = NULL;
    if (alloc_type && !(ft = LuaForeignType_GetOrCreate(L, alloc_type)))
        lua_pop(L, 1); /* error message */
    bool untyped = !ft || !ft->ft_mtname;
    if (untyped && (typed_only || !byte_type)) return false;

    int top = lua_gettop(L);
    creating_base = true;
    if (!untyped && !UNIQTYPE_IS_POINTER_TYPE(alloc_type))
    {
        LuaProxy *p;
        if (ft->ft_getfrom(L, base, ft)
                || !(p = LuaProxy_Untyped(L, -1)) || p->p_ptr != base)
            lua_settop(L, top);
    }
    if (lua_gettop(L) == top)
    {
        LuaForeignType *arr = LuaForeignType_GetOrCreate(L,
                __liballocs_get_or_create_flexible_array_type(
                    untyped ? byte_type : alloc_type));
        if (!arr || arr->ft_getfrom(L, base, arr))
        {
            creating_base = false;
            lua_settop(L, top);
            return false;
        }
    }
    creating_base = false;

    register_base(L, -1);
    ((LuaProxy *)lua_touserdata(L, -1))->pr_untyped = untyped;
    return true;
}

bool LuaProxy_GetOrCreateBase(lua_State *L, void *addr)
{
    return get_or_create_base(L, addr, false);
}

bool LuaProxy_GetOrCreateTypedBase(lua_State *L, void *addr)
{
    return get_or_create_base(L, addr, true);
}

/* ---- generic vtable for proxy-kinded types ------------------------------ */

int LuaProxy_GetFrom(lua_State *L, void *data, LuaForeignType *ft)
{
    if (LuaProxy_GetOrCreateBase(L, data))
    {
        LuaProxy *base = (LuaProxy *)lua_touserdata(L, -1);
        if (base->pr_type == ft && base->p_ptr == data)
            return 0; /* the base proxy is the result */

        /* Derived/interior proxy: anchor the base in uservalue 1. */
        LuaProxy_PushNew(L, data, ft);
        lua_insert(L, -2);
        lua_setiuservalue(L, -2, 1);
        return 0;
    }
    LuaProxy_PushNew(L, data, ft);
    return 0;
}

/* After a struct was copied to `region` (raw, not the stack): what its pointers
 * refer to is held by the copy too. */
void LuaProxy_HoldCopied(void *region, const struct uniqtype *t)
{
    if ((uintptr_t)region % sizeof (void *) != 0) return; /* no pointers in it */
    size_t nwords = UNIQTYPE_SIZE_IN_BYTES(t) / sizeof (void *);
    const void **words = region;
    bool pointers = ss_type_has_pointer(t);
    for (size_t i = 0; i < nwords; ++i)
    {
        /* Any handle, as Alaska drops the count of any in an object it frees;
         * other pointers by liballocs' policies. */
        if (ss_is_handle(words[i])) ss_inc_refcount((void *)words[i]);
        else if (pointers && words[i] && ss_type_pointer_at(t, i * sizeof (void *)))
            __notify_ptr_write(&words[i], words[i]);
    }
}

/* ft_storeinto to memory just made. (Elsewhere no whole struct is stored but on
 * the stack.) */
int LuaProxy_StoreNew(lua_State *L, int idx, void *dest, LuaForeignType *ft)
{
    int r = ft->ft_storeinto(L, idx, dest, ft);
    if (r == 0 && UNIQTYPE_KIND(ft->ft_type) == COMPOSITE) LuaProxy_HoldCopied(dest, ft->ft_type);
    return r;
}

int LuaProxy_CopyFrom(lua_State *L, void *data, LuaForeignType *ft)
{
    size_t size = UNIQTYPE_SIZE_IN_BYTES(ft->ft_type);
    void *chunk = totally_malloc(size);
    if (!chunk)
    {
        lua_pushstring(L, "out of memory copying foreign value");
        return -1;
    }
    __liballocs_set_alloc_type(ss_translate(chunk), ft->ft_type);
    memcpy(ss_translate(chunk), ss_translate(data), size);
    LuaProxy_PushNew(L, chunk, ft);
    LuaProxy_Register(L, -1);
    LuaProxy_HoldCopied(ss_translate(chunk), ft->ft_type);
    totally_free(chunk); /* the proxy's policy reference keeps the chunk alive */
    return 0;
}

/* Accept a proxy whose type is ft, or whose type leads to ft through the
 * offset-0 first-member chain (C struct inheritance: a derived proxy is
 * acceptable where the base is expected). */
bool LuaProxy_TypeAcceptable(LuaForeignType *have, LuaForeignType *want)
{
    if (have == want) return true;
    const struct uniqtype *t = have->ft_type;
    while (UNIQTYPE_IS_COMPOSITE_TYPE(t) && UNIQTYPE_COMPOSITE_MEMBER_COUNT(t) > 0
            && t->related[0].un.memb.off == 0)
    {
        t = t->related[0].un.memb.ptr;
        if (t == want->ft_type) return true;
    }
    return false;
}

int LuaProxy_StoreInto(lua_State *L, int idx, void *dest, LuaForeignType *ft)
{
    idx = lua_absindex(L, idx);
    LuaProxy *p = LuaProxy_Untyped(L, idx);
    if (p && LuaProxy_TypeAcceptable(p->pr_type, ft))
    {
        memcpy(ss_translate(dest), ss_translate(p->p_ptr),
                UNIQTYPE_SIZE_IN_BYTES(ft->ft_type));
        return 0;
    }

    /* Try to convert the value through the type's constructor. */
    if (ft->ft_constructor)
    {
        int top = lua_gettop(L);
        lua_pushvalue(L, idx);
        if (ft->ft_constructor(L, top + 1, ft) == 0)
        {
            LuaProxy *tmp = (LuaProxy *)lua_touserdata(L, -1);
            memcpy(ss_translate(dest), ss_translate(tmp->p_ptr),
                    UNIQTYPE_SIZE_IN_BYTES(ft->ft_type));
            lua_settop(L, top);
            return 0;
        }
        /* constructor pushed an error message; drop the copied value below it */
        lua_remove(L, top + 1);
        return -1;
    }

    lua_pushfstring(L, "expected value of foreign type '%s', got %s",
            UNIQTYPE_NAME(ft->ft_type), luaL_typename(L, idx));
    return -1;
}

void *LuaProxy_GetDataPtr(lua_State *L, int idx, LuaForeignType *ft)
{
    LuaProxy *p = LuaProxy_Untyped(L, idx);
    if (!p || !LuaProxy_TypeAcceptable(p->pr_type, ft)) return NULL;
    return p->p_ptr;
}

#define SIZE_UNKNOWN ((unsigned long)-1)

/* Recursive walk clearing every tracked pointer slot in a region (the manual
 * counterpart of the Python port's Proxy_ClearRef traversal): drop the strong
 * SLOT_REFS entry and NULL the C slot so a later __notify_free cannot follow
 * a dangling field. */
static void clear_tracked_slots(void *region, struct uniqtype *t, unsigned long size)
{
    if (!t) return;
    if (UNIQTYPE_IS_POINTER_TYPE(t))
    {
        if (size < sizeof (void *)) return;
        const void **slot = (const void **)region;
        if (*slot)
        {
            void *old = (void *)*slot;
            lp_delref(NULL, slot);
            *slot = NULL;
            ss_dec_refcount(old);
        }
    }
    else if (UNIQTYPE_IS_ARRAY_TYPE(t))
    {
        struct uniqtype *et = UNIQTYPE_ARRAY_ELEMENT_TYPE(t);
        if (!et) return;
        unsigned long esz = UNIQTYPE_SIZE_IN_BYTES(et);
        unsigned long n = UNIQTYPE_ARRAY_LENGTH(t);
        if (n == UNIQTYPE_ARRAY_LENGTH_UNBOUNDED)
            n = size == SIZE_UNKNOWN || !esz ? 1 : size / esz;
        for (unsigned long i = 0; i < n; ++i)
            clear_tracked_slots((char *)region + i * esz, et, esz);
    }
    else if (UNIQTYPE_IS_COMPOSITE_TYPE(t))
    {
        unsigned nmemb = UNIQTYPE_COMPOSITE_MEMBER_COUNT(t);
        for (unsigned i = 0; i < nmemb; ++i)
        {
            unsigned long off = t->related[i].un.memb.off;
            unsigned long rest = size == SIZE_UNKNOWN ? size : size > off ? size - off : 0;
            clear_tracked_slots((char *)region + off, t->related[i].un.memb.ptr, rest);
        }
    }
}

int LuaProxy_Release(lua_State *L)
{
    LuaProxy *p = LuaProxy_Untyped(L, 1);
    if (!p) return luaL_error(L, "release: not a foreign proxy");
    if (!p->p_ptr) return 0; /* already released/collected */

    void *raw = ss_translate(p->p_ptr);
    struct uniqtype *t = ss_alloc_get_type(p->p_ptr);
    if (!t) t = (struct uniqtype *)p->pr_type->ft_type;
    char *base = alloc_get_base(raw);
    unsigned long size = alloc_get_size(raw);
    clear_tracked_slots(raw, t,
            base && size ? (unsigned long)(base + size - (char *)raw) : SIZE_UNKNOWN);

    if (p->pr_registered)
    {
        if (owner_drop(L, p))
        {
            if (ss_is_handle(p->p_ptr))
                ss_release_handle(p->p_ptr, lp_policy_id);
            else
                __liballocs_detach_lifetime_policy(lp_policy_id, ss_translate(p->p_ptr));
        }
        push_cache(L);
        lua_rawgeti(L, -1, addr_key(p->p_ptr));
        if (lua_rawequal(L, -1, 1))
        {
            lua_pushnil(L);
            lua_rawseti(L, -3, addr_key(p->p_ptr));
        }
        lua_pop(L, 2);
        p->pr_registered = false;
    }
    /* The backing chunk may be gone now; poison the proxy so later access
     * raises instead of dereferencing freed memory. */
    p->p_ptr = NULL;
    return 0;
}

/* Port of Proxy_RetainStoredPtr: after a pointer store, keep the stored-from
 * proxy alive while the slot references it, covering values liballocs cannot
 * track (ffi closure trampolines in mmap'd memory). For liballocs-tracked
 * values the GC-policy addref already recorded a SLOT_REFS entry keyed by
 * `dest`; detect that and skip to avoid double-tracking. Only registered base
 * proxies are retained. */
void LuaProxy_RetainStoredPtr(lua_State *L, int val_idx, const void **dest, const void *val)
{
    if (!val) return;
    val_idx = lua_absindex(L, val_idx);
    LuaProxy *p = LuaProxy_Untyped(L, val_idx);
    if (!p || p->p_ptr != (void *)val) return;

    dest = ss_slot_key(dest);
    push_slot_refs(L);
    if (lua_rawgeti(L, -1, addr_key(dest)) != LUA_TNIL)
    {
        lua_pop(L, 2); /* the GC policy already manages this slot */
        return;
    }
    lua_pop(L, 1);

    /* Retain only when this proxy is the registered base for val. */
    if (cache_get(L, val))
    {
        if (lua_touserdata(L, -1) == (void *)p)
        {
            lua_rawseti(L, -2, addr_key(dest)); /* SLOT_REFS[dest] = proxy */
            lua_pop(L, 1);                      /* the SLOT_REFS table */
        }
        else
            lua_pop(L, 2); /* the fetched proxy + SLOT_REFS */
    }
    else
        lua_pop(L, 1); /* just SLOT_REFS (cache_get pushed nothing) */
}

void LuaProxy_SetupType(LuaForeignType *ft)
{
    ft->ft_constructor = NULL;
    ft->ft_getfrom = LuaProxy_GetFrom;
    ft->ft_copyfrom = LuaProxy_CopyFrom;
    ft->ft_storeinto = LuaProxy_StoreInto;
    ft->ft_getdataptr = LuaProxy_GetDataPtr;
}
