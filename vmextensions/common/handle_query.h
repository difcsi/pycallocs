#ifndef STACKSCAN_HANDLE_QUERY_H
#define STACKSCAN_HANDLE_QUERY_H

/*
 * Handle-aware liballocs glue ("translate-then-index") -- HEADER-ONLY, always-inline.
 *
 * liballocs indexes every allocation by its real address in the pageindex /
 * bigalloc tree, which only spans canonical (lower-half) addresses. An Alaska
 * handle is a non-canonical pointer with bit 63 set; handing one straight to a
 * liballocs query indexes a top-bit-set address and faults (a hard SIGSEGV -- see
 * docs/liballocs-alaska-integration.md). Each wrapper therefore translates a
 * handle to its backing pointer with alaska_translate() *before* the normal
 * address-indexed query. alaska_translate() is a no-op on non-handles, so every
 * wrapper is safe to call on an arbitrary pointer (handle or raw).
 *
 * Everything here is `static inline __attribute__((always_inline))` so consumers
 * only need to #include this header -- there is no library to link.
 *
 * liballocs is assumed to be ALWAYS present: its query and lifetime-policy symbols
 * are declared as ordinary externs and called directly. (The pycallocs extension
 * links -lallocs and runs under the liballocs preload, so these resolve at load.)
 *
 * Alaska is a *configure-time* option, selected by the build (the full Alaska
 * handle-transforming compiler) and signalled to this header by defining the
 * SS_HAVE_ALASKA macro. When SS_HAVE_ALASKA is defined the wrappers bind to the
 * Alaska runtime (translate, pin/unpin); otherwise pointers are never handles, so
 * translate becomes a compile-time passthrough and the pin operations no-op.
 */


#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct uniqtype;
struct allocator;

#define SS_ALWAYS_INLINE static inline __attribute__((always_inline))

#ifdef SS_HAVE_ALASKA
/* Alaska: handle -> backing+offset, passthrough on non-handles
 * (libalaska / libalaska_translate_native.a). */
extern void *alaska_translate(void *ptr);
/* Set when a handle is translated: a raw address of an Alaska object was handled
 * (see SS_SCRUBBED below). Not thread-local, which would cost a TLS lookup per
 * entry: the VM's lock orders the entry points, and a race costs a scrub, or a
 * page compacted later, nothing worse. */
extern int ss_raw_seen;

/* Alaska: pin/unpin a handle so the relocating GC will not move its backing
 * object while pinned. No-ops on non-handles. (libalaska, core/translate.cpp) */
extern void alaska_pin(void *ptr);
extern void alaska_unpin(void *ptr);
extern int  alaska_is_pinned(void *ptr);

/* Alaska's handle allocator, under the name its header gives it. */
#ifdef ALASKA_PREFIXED_NAMES
extern void *alaska_halloc(size_t size);
extern void alaska_hfree(void *ptr);
#else
extern void *halloc(size_t size);
extern void hfree(void *ptr);
#endif

/* Alaska: bump/drop a handle's reference count -- the same operation the Alaska
 * compiler inserts at instrumented pointer stores (runtime/rt/refcount.cpp). When
 * the count reaches 0 the handle's backing object becomes eligible for reclamation
 * by Anchorage (off-stack) and any refcount-nonzero cycles are collected by its
 * trial-deletion cycle collector. No-ops on non-handles (the runtime checks the
 * tag bit). pycallocs calls these for stores its own (non-Alaska-compiled) C code
 * makes, which the compiler passes never see.
 *
 * Weak, because not every Alaska runtime counts references: the plain
 * `anchorage` one is built without ALASKA_ENABLE_REFCOUNT and has neither
 * symbol, and an extension that required them could not be loaded against it.
 * There the two wrappers below do nothing, as they do without Alaska at all;
 * what a count would have kept alive is simply never reclaimed (ss_hold_handle). */
extern void alaska_inc_refcount(void *ptr) __attribute__((weak));
extern void alaska_dec_refcount(void *ptr) __attribute__((weak));
/* Only in a runtime with the collector. */
extern unsigned long alaska_collect_cycles(void) __attribute__((weak));

/* liballocs' allocator for Alaska's heap, which libalaska defines. Weak, for an
 * Alaska that has none. */
struct allocator;
extern struct allocator __alaska_heap_allocator __attribute__((weak));

/* Alaska: a call through a pointer passes handles to code it did not compile only
 * while that code is registered, addresses otherwise. Weak, for an Alaska that
 * always passes addresses. */
extern void alaska_add_handle_callee(void *fn) __attribute__((weak));
extern void alaska_remove_handle_callee(void *fn) __attribute__((weak));
#endif /* SS_HAVE_ALASKA */

/* liballocs query aliases (query.c): __liballocs_get_base /
 * __liballocs_get_alloc_size / __liballocs_get_outermost_type /
 * __liballocs_get_leaf_allocator. */
extern void           *alloc_get_base(void *);
extern unsigned long   alloc_get_size(void *);
extern struct uniqtype *alloc_get_type(void *);
extern struct allocator *alloc_get_allocator(void *);
/* liballocs lifetime-policy API. */
extern void __liballocs_attach_lifetime_policy(int policy_id, const void *obj);
extern void __liballocs_detach_lifetime_policy(int policy_id, const void *obj);

/* Whether the build was configured with the Alaska handle transformation.
 * A compile-time constant in this configure-time model. */
SS_ALWAYS_INLINE _Bool ss_libalaska_is_present(void)
{
#ifdef SS_HAVE_ALASKA
	return 1;
#else
	return 0;
#endif
}

/* Non-zero iff `ptr` is an Alaska handle (non-canonical, bit 63 set -- the same
 * test the Alaska runtime uses, alaska.hpp). Always 0 without Alaska, where no
 * pointer is ever a handle. Lets callers tell apart handle-backed objects (whose
 * lifetime Alaska refcounts) from raw pointers like libffi closure trampolines. */
SS_ALWAYS_INLINE int ss_is_handle(const void *ptr)
{
#ifdef SS_HAVE_ALASKA
	return (intptr_t) ptr < 0;
#else
	(void) ptr;
	return 0;
#endif
}

/* Translate a handle to its backing pointer; pass non-handles through. */
SS_ALWAYS_INLINE void *ss_translate(void *ptr)
{
#ifdef SS_HAVE_ALASKA
	if ((intptr_t) ptr < 0) ss_raw_seen = 1;
	return alaska_translate(ptr);
#else
	return ptr;
#endif
}

/* Read or write an object in place, whatever other threads do meanwhile: Alaska
 * leaves it where it is while the handle is in a stopped thread's stack, and an
 * address does not count. Use the address only until ss_end_access. The asm has the
 * slot's address, so that the compiler keeps the slot: a volatile one is not enough
 * for gcc 10. */
struct ss_access { void *handle; };
#define SS_KEEP_SLOT(access) __asm__ volatile("" : : "r"(access) : "memory")
SS_ALWAYS_INLINE void *ss_begin_access(struct ss_access *access, void *ptr)
{
	access->handle = ptr;
	SS_KEEP_SLOT(access);
	return ss_translate(ptr);
}
SS_ALWAYS_INLINE void ss_end_access(struct ss_access *access)
{
	SS_KEEP_SLOT(access);
	access->handle = 0;
	SS_KEEP_SLOT(access);
}

/* Pin a handle so its backing object cannot be relocated by the GC until the
 * matching ss_unpin(). Translate after pinning to obtain a backing pointer that
 * stays valid across a GC safepoint. No-op without Alaska / on non-handles. */
SS_ALWAYS_INLINE void ss_pin(void *handle)
{
#ifdef SS_HAVE_ALASKA
	alaska_pin(handle);
#else
	(void) handle;
#endif
}

/* Release a pin taken with ss_pin(). No-op without Alaska / on non-handles. */
SS_ALWAYS_INLINE void ss_unpin(void *handle)
{
#ifdef SS_HAVE_ALASKA
	alaska_unpin(handle);
#else
	(void) handle;
#endif
}

/* Non-zero iff `handle` is a handle currently pinned against GC relocation.
 * Returns 0 without Alaska / on non-handles. */
SS_ALWAYS_INLINE int ss_ispinned(void *handle)
{
#ifdef SS_HAVE_ALASKA
	return alaska_is_pinned(handle);
#else
	(void) handle;
	return 0;
#endif
}

/* Increment a handle's reference count: records that one more live slot (a C
 * struct field, or a proxy's owned base handle) holds this handle. No-op without
 * Alaska, with an Alaska runtime that does not count references, and on
 * non-handles. */
SS_ALWAYS_INLINE void ss_inc_refcount(void *handle)
{
#ifdef SS_HAVE_ALASKA
	if (&alaska_inc_refcount) alaska_inc_refcount(handle);
#else
	(void) handle;
#endif
}

/* Decrement a handle's reference count: a slot that held this handle is being
 * overwritten or destroyed. Reaching 0 makes the backing object reclaimable by
 * Anchorage. No-op without Alaska, with an Alaska runtime that does not count
 * references, and on non-handles. */
SS_ALWAYS_INLINE void ss_dec_refcount(void *handle)
{
#ifdef SS_HAVE_ALASKA
	if (&alaska_dec_refcount) alaska_dec_refcount(handle);
#else
	(void) handle;
#endif
}

/* Is a handle its allocation's base? Its registered proxy holds the object by
 * the lifetime policy then (ss_hold_handle), and by a count otherwise: a proxy
 * at an interior key would share the base proxy's policy bit. */
SS_ALWAYS_INLINE _Bool ss_is_base_handle(void *handle)
{
	void *raw = ss_translate(handle);
	return alloc_get_base(raw) == raw;
}

/* A base proxy's hold on a handle's object: its lifetime policy, as on any other
 * object, so that hfree() only lets go of it. Without Alaska's collector the
 * policy stays for good (ss_release_handle), as nothing would tell when C no
 * longer refers to the object, and the proxy takes a count as well, as before. */
SS_ALWAYS_INLINE void ss_hold_handle(void *handle, int policy_id)
{
#ifdef SS_HAVE_ALASKA
	if (!&alaska_collect_cycles) ss_inc_refcount(handle);
	__liballocs_attach_lifetime_policy(policy_id, ss_translate(handle));
#else
	(void) handle;
	(void) policy_id;
#endif
}

/* Mirror of ss_hold_handle. The object is counted across the detach, so one that
 * nobody holds then goes to the collector, which the decrement wakes: a count is
 * what makes the collector look at it. A policy_id < 0 says the policy is
 * another proxy's (a successor's, whose attach found it set): only a count of our
 * own is dropped. */
SS_ALWAYS_INLINE void ss_release_handle(void *handle, int policy_id)
{
#ifdef SS_HAVE_ALASKA
	if (!&alaska_collect_cycles)
	{
		ss_dec_refcount(handle);
		return;
	}
	if (policy_id < 0) return;
	ss_inc_refcount(handle);
	__liballocs_detach_lifetime_policy(policy_id, ss_translate(handle));
	ss_dec_refcount(handle);
#else
	(void) handle;
	(void) policy_id;
#endif
}

/* Have C call `code`, a closure, with handles, until ss_remove_handle_callee. */
SS_ALWAYS_INLINE void ss_add_handle_callee(void *code)
{
#ifdef SS_HAVE_ALASKA
	if (&alaska_add_handle_callee) alaska_add_handle_callee(code);
#else
	(void) code;
#endif
}

SS_ALWAYS_INLINE void ss_remove_handle_callee(void *code)
{
#ifdef SS_HAVE_ALASKA
	if (&alaska_remove_handle_callee) alaska_remove_handle_callee(code);
#else
	(void) code;
#endif
}

/* Is it the allocator of Alaska's heap? Never without Alaska. */
SS_ALWAYS_INLINE _Bool ss_is_alaska_allocator(const struct allocator *a)
{
#ifdef SS_HAVE_ALASKA
	return a && a == &__alaska_heap_allocator;
#else
	(void) a;
	return 0;
#endif
}

/* Do this allocator's objects have liballocs lifetime policies? An allocator says
 * so itself; the liballocs for Alaska's dev line still has a list, in a macro of
 * this name. For users of liballocs' allocmeta.h. */
#ifdef ALLOCATOR_HANDLE_LIFETIME_INSERT
#define SS_ALLOCATOR_HAS_LIFETIMES(a) ((a) && ALLOCATOR_HANDLE_LIFETIME_INSERT(a))
#else
#define SS_ALLOCATOR_HAS_LIFETIMES(a) ((a) && (a)->has_lifetime_insert)
#endif

/* Base address of the allocation containing `ptr`, or NULL if unknown. */
SS_ALWAYS_INLINE void *ss_alloc_get_base(void *ptr)
{
	return alloc_get_base(ss_translate(ptr));
}

/* Size in bytes of that allocation, or 0 if unknown. */
SS_ALWAYS_INLINE unsigned long ss_alloc_get_size(void *ptr)
{
	return alloc_get_size(ss_translate(ptr));
}

/* Outermost uniqtype of that allocation, or NULL if unknown/untyped. */
SS_ALWAYS_INLINE struct uniqtype *ss_alloc_get_type(void *ptr)
{
	return alloc_get_type(ss_translate(ptr));
}

/* The liballocs allocator managing that allocation ("alaska" for handle-backed
 * objects), or NULL if unknown. */
SS_ALWAYS_INLINE struct allocator *ss_alloc_get_allocator(void *ptr)
{
	return alloc_get_allocator(ss_translate(ptr));
}

// takes multiple arguments, is an assert
#ifdef SS_HAVE_ALASKA
#define SS_ASSERT_PINNED(handles,...) do { \
	assert(ss_libalaska_is_present()); \
	void *handles_array[] = {__VA_ARGS__}; \
	for (size_t i = 0; i < sizeof(handles_array)/sizeof(handles_array[0]); ++i) \
		assert(ss_ispinned(handles_array[i])); \
} while(0)
#else
/* Without Alaska there are no handles to pin: pinning is vacuously satisfied. */
#define SS_ASSERT_PINNED(handles,...) ((void)0)
#endif

/* Alaska's collections must stop a thread that runs C, whose locals may be all that
 * refers to an object, or that is here, between translating a handle and using the
 * address. Alaska knows the threads made after it was loaded, not a VM's: each
 * joins at its first entry point, until it ends. (What a proxy refers to needs no
 * stack scan: the lifetime policy holds it.) Weak, for an Alaska that has none.
 * The flag is initial-exec: a load, where a dynamic one would be a call. */
#ifdef SS_HAVE_ALASKA
extern void alaska_join_thread(void) __attribute__((weak));
extern __thread char ss_joined __attribute__((tls_model("initial-exec")));
SS_ALWAYS_INLINE void ss_join(void)
{
	if (__builtin_expect(ss_joined, 1)) return;
	ss_joined = 1;
	if (&alaska_join_thread) alaska_join_thread();
}
#else
SS_ALWAYS_INLINE void ss_join(void) {}
#endif

/* Alaska compacts a page only if no word on a stopped thread's stack points into
 * it, dead or not, and later frames regrow over dead ones without writing every
 * slot. So a VM entry point whose callees handled raw addresses of Alaska objects
 * (a foreign call, a field access) clears the stack they used before it returns:
 * SS_SCRUBBED defines `name` as a wrapper of `name##_impl` (the body that follows)
 * that does so when ss_raw_seen says one was handled. The wrapper's own frame
 * keeps only VM values. (stack_scrub.c) */
#ifdef SS_HAVE_ALASKA
void ss_scrub_dead_stack(void);
#define SS_SCRUB_IF_SEEN() do { if (ss_raw_seen) { ss_raw_seen = 0; ss_scrub_dead_stack(); } } while (0)
#define SS_SCRUBBED(ret, name, params, args) \
	static __attribute__((noinline)) ret name##_impl params; \
	static ret name params { ss_join(); ret r = name##_impl args; SS_SCRUB_IF_SEEN(); return r; } \
	static __attribute__((noinline)) ret name##_impl params
#define SS_SCRUBBED_VOID(name, params, args) \
	static __attribute__((noinline)) void name##_impl params; \
	static void name params { ss_join(); name##_impl args; SS_SCRUB_IF_SEEN(); } \
	static __attribute__((noinline)) void name##_impl params
#define SS_RAW_SEEN() (ss_raw_seen = 1)
#else
#define SS_SCRUBBED(ret, name, params, args) static ret name params
#define SS_SCRUBBED_VOID(name, params, args) static void name params
#define SS_RAW_SEEN() ((void) 0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* STACKSCAN_HANDLE_QUERY_H */
