# liballocs ↔ Alaska integration: translate-then-index

Goal: make liballocs answer metadata queries (`alloc_get_base/size/type`) for
objects allocated by Alaska's `halloc`. The query-side glue is the header-only
`vmextensions/common/handle_query.h`. The allocator-side support lives in
Alaska. (This note was written for the retired stackscan repo,
where the glue originated; the CTests it cites, e.g. `tests/halloc_type`, live
there.)

## The obstacle

Alaska's `halloc()` returns a **handle**, not a backing address: a non-canonical
pointer with **bit 63 set** (`(long)p < 0`). The real bytes live elsewhere; the
compiler inserts a translation at every handle dereference. liballocs, in
contrast, indexes every allocation by its **real address** in a pageindex /
bigalloc tree that only spans canonical lower-half addresses. And it knows
nothing of how Alaska lays out its heap: that a backing address is an object's,
where the object starts, how big it is, of what type.

## The solution: translate-then-index + libalaska's own liballocs allocator

Two cooperating halves:

### 1. Translate (query side) — `src/handle_query.c`

Before any address-indexed liballocs query, translate a handle to its backing
pointer with `alaska_translate()` (a no-op on non-handles, so the wrappers are
safe on arbitrary pointers). This removes the top-bit pageindex SIGSEGV and
points the query at the right memory. See `ss_alloc_get_base/size/type` /
`ss_translate`. liballocs only ever sees raw backing pointers — it never learns
about handles.

### 2. Index (allocator side) — libalaska's liballocs allocator

libalaska built with `ALASKA_ENABLE_LIBALLOCS` (pycallocs' build turns it on)
defines `__alaska_heap_allocator`, a liballocs allocator, in
`contrib/alaska/runtime/rt/liballocs_allocator.c`. liballocs has nothing specific
to Alaska.

- **Registration.** libalaska registers its heap, and each huge object's mapping,
  with liballocs as a bigalloc of that allocator.
- **base** comes from Alaska's page table, **size** is the caller's **exact
  requested size**, which each object's page keeps, so heap-array lengths are
  exact.
- **type** is in the object's 8-byte trailer, a liballocs `struct insert`, written
  at allocation: allocscc stashes each halloc call site in liballocs'
  `__current_allocsite` TLS, and libalaska asks liballocs for the site's
  `uniqtype` the first time it sees the site. The trailer moves with the object in
  compaction and `hrealloc`.

The allocator is **not cacheable**: Alaska's GC compacts/relocates objects, so a
cached base/size could go stale.

### Lifetimes

The trailer also has the object's lifetime-policy mask, and the allocator says so
to liballocs (`has_lifetime_insert`). One bit is Alaska's own: the program, and
its collector, still have the object. An object is freed once no bit is left:

- `hfree` drops Alaska's bit, unless a refcount still references the object: then
  the object is the collector's.
- The collector frees an object only if Alaska's bit is the only one.
- When a client detaches the last policy, liballocs calls the allocator's `free`.

A base proxy holds an Alaska object by pycallocs' own policy, as it holds anything
else. Its release counts the object across the detach (`ss_release_handle`), so
one that nobody holds then goes to the collector. An Alaska runtime without the
collector (`alaska-anchorage`, `alaska-refcount-anchorage`) frees at `hfree`
whatever the count, so there a proxy leaves the policy on: nothing would tell
when C no longer refers to the object, so it is never freed (`ss_hold_handle`).

## Current status (`tests/halloc_type`)

```text
halloc=0x… is_handle=1 backing=0x…
liballocs: allocator=alaska base=0x… size=24 type=0x… name=__ARR_point
RESULT: liballocs answered base/size/type for the halloc'd object
```

The query is handled by the **`alaska`** allocator (`__alaska_heap_allocator`), not the generic-malloc one -- both tests assert this
via `ss_alloc_get_allocator(h)->name == "alaska"`.

i.e. liballocs reports the base, the exact requested size (24 for a `struct
point`, not Alaska's 32-byte size class) and the type. The outermost type of a
heap allocation is liballocs' array-of-element type (`__ARR_point`), exactly as
for a plain `malloc(sizeof(struct point))`. `halloc_type` drills into the
returned uniqtype and asserts the full `struct point` layout (3 members x/y/z at
offsets 0/8/16, each a `long`). The test passes; it used to be registered
`WILL_FAIL` while typing was unimplemented.

`tests/malloc_type` is the same check for the **transparent path**: the program
calls plain `malloc`/`free` and never names Alaska; the Alaska compiler pass
rewrites malloc→halloc, and liballocs still recovers the exact type. The catch is
allocsite metadata: allocscc types the *source* `malloc` site, but the binary
calls `halloc`, so the allocsite matcher must also recognise the rewritten call.
`LIBALLOCS_ALLOC_FNS` is *additive* to allocscc's defaults (malloc/calloc/realloc/
memalign), so registering just the **halloc** family (as `halloc_type` does)
covers both: defaults type the source malloc, and the added halloc matches and
wraps the rewritten call (sets `__current_allocsite`). Listing malloc again would
duplicate its `__wrap_malloc` stub and fail to compile.

## Files

| Where | What |
| --- | --- |
| `vmextensions/common/handle_query.h` | translate-then-index query glue (`ss_alloc_get_base/size/type/allocator`) |
| `contrib/alaska/runtime/rt/liballocs_allocator.c` | `__alaska_heap_allocator`: registration, queries, types and lifetime policies |
| `contrib/alaska/runtime/rt/liballocs_export.cpp` | raw-pointer helpers (`alaska_object_base/size/requested_size`) |
| `contrib/alaska/runtime/rt/halloc.cpp` | `hfree`, and typing each new object |
| `contrib/liballocs/src/lifetime_policies.c` | attaching and detaching policies, for any allocator with `has_lifetime_insert` |

## Toolchain fix made here

`allocscc` → Alaska compilation was failing for everyone with
`clang-16: error: cannot specify -o when generating multiple output files`.
Root cause: `contrib/alaska/compiler/bin/alaska` stripped `alaska_translate.bc`
from the forwarded `alaska-config` flags with an **exact path** match, but the
prefix it computes via `realpath` differs from the symlinked path
`alaska-config` emits (`pycallocs/contrib/stackscan/…` vs the resolved
`/home/.../stackscan/…`). The `.bc` then leaked into the `clang -c` step as a
second input. Fixed by matching on basename (`${flag##*/}`), which is robust to
path aliasing.

## Known limitations / follow-ups

- **Localization** moves objects into `LocalityPage`s, which implement neither
  `object_base` nor `mapping_of`: liballocs cannot find such an object at all.
  (Sized-page compaction and `hrealloc` are covered; `tests/py/relocate` checks
  both.)
