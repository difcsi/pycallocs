# LinkPy

LinkPy is a smarter linker that can link Python code!

At the moment, LinkPy is a linker auditor, but in an ideal world, it should be within the linker.

For pass-by-value functions, LinkPy is a stand-alone solution that can be used to link C code from and to Python code: It reflects on user-defined C types, and generates the necessary packing and unpacking shims during load.

LinkPy recovers function types from the DWARF embedded in the stub init library.
DWARF is the sole source of types; the old `signatures.lmap` text file has been
removed. (`FunLinkEntry::to_string()` and the matching parse still exist, so an
entry can be round-tripped as a string in memory — that is how the type-checker
runner below is fed — but nothing reads or writes an `.lmap` file on disk.)

The DWARF also carries the *struct layouts* of any by-value aggregate a stub
function passes or returns, so the auditor emits those struct definitions into
the generated `linkstub.cpp` ahead of the trampolines (`load_dwarf_structs` in
`dwarfmap.cpp`). No struct types are hard-coded.

## Loading at runtime (`dlopen`)

The link-stub redirect happens in `la_objsearch`, which the dynamic linker calls
both for load-time `DT_NEEDED` dependencies *and* for `dlopen`. So a program need
not link `libinit.so` at load time: it can resolve the foreign functions at
runtime with `dlopen("libinit.so")` + `dlsym`, and the auditor swaps in the
JIT-compiled `liblinkstub.so` just the same. The match is by *basename*, so the
init library is recognised however the caller spells it — a bare soname
(`"libinit.so"`), a relative path (`"./libinit.so"`), or an absolute one.

The auditor generates and compiles the stub in a private temporary directory
(`mkdtemp` under `$TMPDIR`/`/tmp`), not in `./gen` and `./dist` under the caller's
CWD, and hands the loader the stub's absolute path. So the redirect resolves
regardless of the working directory the `dlopen` was issued from, and nothing is
written into — or required to pre-exist in — the caller's tree; the temp dir is
removed at process exit (the `.so` stays mapped until then). (`LD_AUDIT` must still
be set on the process; without it nothing intercepts the load and the stub aborts
with *"forgot to load auditor"*.) See the `*_dlopen_divide` tests
(`add_linkpy_test(dlopen_divide ... DLOPEN)`) for an end-to-end example in both
languages.

## Linking ahead of time

`linkpygen` writes the linkstub at build time instead of at every start. It is
the auditor's generator (`common/linkgen.cpp`) behind a command line: it reads
the stub init library's DWARF, checks that each function exists, generates and
compiles the stub with the same template and build command, and writes the
result as `libinit.so`. The program links that library in place of the stub
init library (or `dlopen`s it) and runs without `LD_AUDIT`. CMake projects use
`linkpy_prelink()` (`linkstub.cmake`), which runs it as a build step and
exports an imported target `<name>_lib`. It is defined in `linker/` and
callable from there and its subdirectories (it reads that directory's
variables), not from any CMake project. `OUTPUT_DIR` must not be the stub
library's own output directory: `libinit.so` would replace it (`linkpygen`
refuses `-o` equal to `--init`):

```text
linkpy_prelink(app_link INIT app_init CALLEE python OUTPUT_DIR ${CMAKE_BINARY_DIR}/lib
               INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(app PRIVATE app_link_lib)
```

`HOST python|lua` and `CROSS_BYREF` give a cross-language stub the same
settings as `LINKPY_HOST_LANG` and `LINKPY_CROSS_BYREF`. The library's soname
is `libinit.so`, as the stub's, so a program built against either loads the
other's by name.

Fixing the stub at build time gives up three things the auditor does at load
time:

- The build-time environment and check replace the run-time ones. The Python
  functions are checked in a child interpreter with the build's `PYTHONPATH`
  (a Lua module in-process with its `LUA_PATH`), plus any `CHECK_PATH`
  directories and the directory the linkstub searches (the output directory,
  or `--init-dir`'s); `NO_CHECK` skips it. Editing those modules does not re-run
  the check: `CHECK_PATH` sources are not build dependencies. The linkstub's
  interpreter still starts from the run-time environment.
- There is no cache. The stub is compiled once, by the build.
- The init directory, which the linkstub puts on the module search path, is
  found from the library's own location (`dladdr`), so the pair can be moved
  together; if that fails it falls back, with a warning, to the directory the
  library was built in. `linkpygen --init-dir <dir>` bakes in a fixed directory, as the
  auditor does.

Under `LD_AUDIT` the auditor still wins: it matches `libinit.so` by name and
hands the loader its own linkstub, so a prelinked program runs unchanged with
the auditor set (`python_simple_divide_prelinked_audited`).

`linkpygen`'s header comment lists its flags. `PRELINK` on `add_linkpy_test`
and `add_linkpy_cross_test` registers a `*_prelinked` twin of a test that
runs the same program against the prelinked library, without the auditor;
`*_prelink_*` and `linkpygen_*` cover what it adds (a missing function, a moved
library, bad arguments). `python_prelink_same_source` and
`lua_prelink_same_source` pin that the two drivers write the same
`linkstub.cpp`.

## Generating headers from Python type hints

`cpython/pyhgen.py` derives a C `*.py.h` stub header from the type hints in a
Python module, so headers need not be hand-written when the signatures are fully
annotated:

```text
python3 cpython/pyhgen.py --src <src_dir> --out <out_dir> [--hand <handwritten_dir>]
```

For each `<mod>.py` it emits `<mod>.py.h`: an `extern` declaration per top-level
function and a `struct` per local class used by one. The supported mapping is
`int → int`, `float → double`, `bool → bool`, `str → const char *`,
`None → void` (return), and an annotated local `class X` → `struct X`. A function
is only emitted when its return and every parameter are annotated; an
unannotated/unsupported signature fails with a precise message rather than
producing a wrong header. With `--hand`, an existing hand-written header wins and
is copied verbatim.

For a module that a program opens with `dlopen`, `linkpytypes` does this itself, and knows
more hints: see "Types from type hints" below.

The generated header then feeds the normal pipeline (pystubgen → stub library →
DWARF → auditor), so nothing downstream changes. See the `python_generated_header`
test (`tests/linker/cpython/`, `add_linkpy_test(generated_header LANG python
GENERATE_HEADERS)`) for an end-to-end example, including a struct return type.

A function with a pointer parameter is declared `LINKPY_TAKES_HANDLES`: C that
Alaska compiles then calls the shim with the handles of its objects instead of
their addresses, so that a proxy Python keeps follows an object Alaska moves.
Other compilers ignore it. A hand-written header can do the same; without it the
shim gets addresses, as it does when called through a function pointer.

## Type-checking Python against C types

`cpython/pytypecheck.py` is the dual of `pyhgen.py`: instead of *generating* C
headers from Python hints, it *checks* a Python module against the C types
LinkPy will bind it to, and reports whether the module is a good candidate for
linking. It is the static form of the question the auditor asks at marshal time
— *does the loaded Python actually match the C signature?*

```text
python3 cpython/pytypecheck.py --src <src_dir> (--include <hdr_dir> | --header <f> | --lmap <f|->)
                             [--strict] [--json] [-q]
```

It reads the C signatures from one of two sources:

* `--include`/`--header` — the `*.py.h` stub headers (same grammar as
  `pystubgen`); this mode also recovers `struct` layouts so class fields are
  checked.
* `--lmap -` — colon-delimited `FunLinkEntry::to_string()` lines on stdin. This
  is an in-memory interchange, **not** a file: nobody writes a `signatures.lmap`.

For the linker/dwarfmap side there is a C++ front end, **`linkpychk`**, so the
type rules live in one place (the Python tool) rather than being re-implemented
in C++:

```text
linkpychk <stub_init.so> <src_dir> [--strict] [--json] [-q]
```

It recovers the C function signatures straight from the stub library's DWARF
with `load_dwarf_map()` (the very reader the auditor uses), serialises them with
`to_string()`, and pipes them into `pytypecheck.py --lmap -`. So the linker
extension can answer *“is the loaded Python a good candidate to bind?”* directly
from the same DWARF it already has, with no intermediate file. Extra flags are
forwarded, so `--json` yields a machine-readable verdict. (Only function
signatures travel this path; struct-field checks require header mode.)

The C→Python mapping is the inverse of pyhgen's (`int → int`, `double/float →
float`, `bool → bool`, `const char * → str`, `void` return `→ None`,
`struct X` / `struct X *` → `class X`). Findings are graded by linkability:
an **error** is a real incompatibility (a declared C function with no matching
Python def, an arity mismatch, or a present-but-contradictory hint), while a
**warning** is a non-fatal gap (a missing hint where C has a concrete type —
gradual typing still binds at runtime). A module is a *good candidate* iff it
has zero errors; the exit code is `0` for a candidate, `1` for errors, `2` on a
usage/parse failure. `--strict` promotes warnings to errors (every linked
signature must be fully and correctly annotated). See the `python_typecheck_*`
tests under `tests/linker/cpython/`.

## Linking Lua

LinkPy links Lua the same way it links Python. The core — DWARF type recovery
(`dwarfmap.cpp`), the `FunLinkEntry` signature model, the stub generator
(`pystubgen`), and heap-hints — is language-neutral, so only the front-end
tooling, the marshalling, and the VM template are Lua-specific. Lua has no native
type syntax, so the Lua tools read **LuaLS / EmmyLua `---@` annotations**:

```lua
local M = {}

---@class Point
---@field x integer
---@field y integer

---@param a integer
---@param b integer
---@return integer
function M.add(a, b) return a + b end

return M
```

* `lua/luahgen.py` — the Lua dual of `pyhgen.py`: derives a C `<mod>.lua.h`
  from the `---@param`/`---@return`/`---@class`/`---@field` hints. The mapping is
  `integer → int`, `number → double`, `boolean → bool`, `string → const char *`,
  no/`nil` return `→ void`, and an annotated `---@class X` `→ struct X`.
* `lua/luatypecheck.py` — the Lua dual of `pytypecheck.py`: checks a `<mod>.lua`
  against the recovered C types (`--include` headers or `--lmap -`). The C++ front
  end is **`lualinkchk`** — the same runner as `linkpychk`, pointed at the Lua
  checker.
* `lua/luacpputils.hpp` + `lua/template_lua.cpp` — the Lua marshalling (the
  dual of `pycpputils.hpp` / `template.cpp`), keeping the same `run_function<T>`
  interface so the auditor's codegen is unchanged. Scalars and by-value structs
  cross C↔Lua; structs are marshalled field-by-field with the same C++26 static
  reflection, through Lua tables instead of attributes.
* **`audit_lua.so`** — the Lua LD_AUDIT library: the same `common/auditor.cpp` built
  with `-DLINKPY_LANG_LUA` so it embeds Lua for its link-time check, where
  `audit.so` runs the Python interpreter in a child process.

The Python and Lua tools share their C-side logic — header/lmap parsing, type
classification, the check grading, and `.h` rendering — in `common/linktypes.py`,
so the two stay in lockstep. The Lua runtime path needs liblua (PUC-Lua 5.3+, for
the integer subtype); CMake discovers it via pkg-config and builds `audit_lua.so`
and the `lua_*` tests when present, skipping them otherwise. The Python and Lua
suites are mirrored under `tests/linker/cpython/` and `tests/linker/lua/` and registered through
the same language-parameterized helpers; see the `lua_*` and `lua_typecheck_*`
tests for end-to-end examples, including a struct return and a header derived from
`---@` hints.

By-reference (pointer) arguments work on the Lua path too: a non-`char*`
pointer argument is wrapped in a **luaproxy** proxy (`vmextensions/lua`) via
`require("luaproxy").proxy_from_address` — the exact mirror of the Python
path's pycallocs proxy — so writes through the proxy propagate back into the
live C object. Like the Python path it needs the liballocs runtime: the caller
compiled with `allocscc` (typed heap), the liballocs preload + base-types
provider, and `luaproxy.so` reachable via `LUA_CPATH`. Both `*_ptr_arg` tests
are gated behind `-DLINKPY_BYREF_TESTS=ON`. Note that luaproxy serves one
`lua_State` per process; under linkpy that state is the linkstub's embedded VM.

## Cross-language calls (Python ↔ Lua)

LinkPy can also bridge two VMs: a **Python program calling Lua functions**, or a
**Lua program calling Python functions**, with the user's C header as the ABI
contract in the middle. The callee side is exactly the existing pipeline (the
`.py.h`/`.lua.h` header → `pystubgen` → `libinit.so` → the callee auditor JITs
`liblinkstub.so` with the `extern "C"` trampolines). What's new is the **host
side**: when `LINKPY_HOST_LANG` names a VM, the auditor appends host-language
binding code to the same linkstub — for a Python host a real CPython module per
foreign scripting module (inserted into `sys.modules`), for a Lua host an
exported `luaopen_linkstub(L)` that fills `package.loaded`. Each generated
wrapper converts host-VM values to C values with the host marshaller
(`linkpy::py` / `linkpy::lua`), calls the trampoline, and converts the result
back; the callee marshaller inside the trampoline does the other half. Host
objects and callee objects never meet — **the user-defined C struct is the
by-value pivot**: `PyObject ↔ struct Point ↔ Lua table`.

The host program loads the bridge through a tiny helper:

```python
# python app.py — Lua callee (audit_lua.so)
import linkpy                      # linker/cpython/linkpy.py (on PYTHONPATH)
shapes = linkpy.load("shapes")     # dlopen ./libinit.so -> auditor redirect
p = shapes.make_point(3, 4)        # crosses Python -> struct Point -> Lua table
shapes.describe(p)
```

```lua
-- lua app.lua — Python callee (audit.so)
local linkpy = require("linkpy")   -- linker/lua/linkpy.lua (on LUA_PATH)
local shapes = linkpy.load("shapes")
local p = shapes.make_point(3, 4)  -- crosses Lua -> struct Point -> Python
shapes.describe(p)
```

Environment, on top of the usual four variables (`LD_AUDIT` names the **callee**
auditor; the host language never changes the auditor binary):

| variable | value |
| --- | --- |
| `LINKPY_HOST_LANG` | `c` (default, today's behavior) \| `python` \| `lua` |
| `HOST_TEMPLATE_PATH` | `cpython/template_host_py.cpp` or `lua/template_host_lua.cpp` (required when host ≠ c) |

and `LINKSTUB_BUILD_CMD` must build in both marshallers (the prebuilt objects,
or both `.cpp` files) with both VMs' include paths but **link only the callee
VM's library** (`linkstub_build_cmd(... CALLEE <vm> HOST <vm>)` writes it): the host VM
belongs to the host process, so host `Py*`/`lua_*` references stay undefined
and resolve against the host interpreter binary (CPython links
`-export-dynamic`; `lua` links `-Wl,-E` — a host binary that exports neither
cannot serve as a cross-language host). Linking the host VM's library instead
would alias two interpreters through ELF interposition, which is also why a
same-language host+callee combination is rejected outright.

Semantics and limits:

* **By value by default.** Scalars (`int`/`double`/`float`/`bool`), `char*`/
  `const char*` strings, and user-defined structs cross as copies through the
  C layout. Without the opt-in below, a pointer parameter or pointer return in
  a cross-language signature is rejected by the auditor before the JIT compile
  with *"by-reference does not cross language boundaries"*.
* **By reference with `LINKPY_CROSS_BYREF=1`.** A pointer parameter then
  crosses as a **proxy handoff**: the generated host wrapper extracts the raw
  address from the host VM's proxy (`allocs.address_of` / luaproxy's
  `address_of`, found through `package.loaded`; a native foreign value of the
  `contrib/lua` fork gives its address with `lua_toforeignaddr`, a path
  compiled only when the host wrapper is built with `-DLUA_USE_LIBALLOCS`,
  which the fork's makefile defines under `LIBALLOCS_CONFIG=1`), it crosses the C trampoline as a plain pointer, and the
  callee marshaller re-proxies it (`proxy_from_address` on either side) — one
  live C object, two VMs, writes visible in both. This requires the liballocs
  runtime (preload + base-types provider), the object to be liballocs-typed
  (e.g. minted from an allocscc-compiled library through the vmextensions
  loaders), and both proxy extensions reachable (`allocs` on `PYTHONPATH`,
  `luaproxy.so` on `LUA_CPATH`). The linkpy helpers load the init library with
  `RTLD_GLOBAL` so the callee VM's library is visible to the proxy extension
  its VM dlopens. Pointer *returns* stay rejected (no ownership story yet).
  See the `cross_*_bump` fixtures, gated behind `-DLINKPY_BYREF_TESTS=ON`.
* **Single callee language per init library** — every stub must carry the same
  `.py.`/`.lua.` marker (now tracked as `FunLinkEntry::lang`).
* **Module names must be free** in the host VM: registration refuses to
  overwrite an existing `sys.modules` / `package.loaded` entry.
* One `libinit.so` per process (the auditor JITs once); calls are expected on
  the thread that loaded the library (the embedded-callee GIL/state pattern is
  the same single-thread one the C-host path uses).

The `cross_*` tests under `tests/linker/cross/` are end-to-end examples of all
of the above, registered via `add_linkpy_cross_test(<fixture> HOST <python|lua>
CALLEE <python|lua>)` in `tests/linker/tests.cmake` — including the negative
pointer-rejection fixture. Unresolved design questions (pointer-return
ownership, typed allocation from the header, lifetime coordination, threading,
symbol hygiene, CI) are collected in
`docs/CROSS_LANGUAGE_OPEN_QUESTIONS.md`.

## Python callers in a debugger's backtrace

Stopped in native code that a Python host reached through a linkpy binding, a
debugger normally shows the interpreter's C frames (`cfunction_call`,
`_PyEval_EvalFrameDefault`, ...) and nothing of the Python functions that made
the call. Under a CPython that provides the *native-call transition* it shows
the Python frames instead, by name and line, then the native frames that
started Python:

```text
#0  divide (a=..., b=...) at linkstub.cpp:49
 ...
#4  _PyUnwind_TransitionShim ()
#5  inner () at app.py:13
#6  outer () at app.py:17
#7  <module> () at app.py:20
#8  _PyEval_EvalFrame (...) at pycore_ceval.h:124
```

The generated host bindings (`linkpy_wrap_<mod>_<fn>`) make their call through
`linkpy::py::call_native` (`common/pycpputils.hpp`), which looks up the
interpreter's `_Py_CallNativeFromPython` once with `dlsym`. Only the
`bytecode-keyed-unwinding` branch of `contrib/cpython` exports it; under any
other Python the lookup finds nothing and the binding calls directly, as
before. Nothing changes at run time either way: the transition's `.eh_frame`
is truthful, so exceptions and `backtrace()` behave as usual, and only its
`.debug_frame`, which debuggers read, names the Python caller. That CPython
also gives the debugger the function names and line numbers, so neither the
program nor gdb needs any setup. The mechanism, its limits and how to build
that CPython are in `docs/bytecode-unwind-poc/README.md`.

The `python_call_native_*` tests cover the call path with and without a
transition. `cross_py_backtrace` drives gdb through a Python-host call and is
only registered when `-DPYTHON` names an interpreter with the entry point.
Such a build should get its own output directory (`-DLINKPY_DIST_DIR=...`), or
it overwrites the tools in `dist/` that the default build tree uses.

A Lua host gets the same: the generated bindings call through
`linkpy::lua::call_native` (`lua/luacpputils.hpp`), which looks up
`lua_callnative` in the hosting interpreter, and a Lua built with
`docs/bytecode-unwind-poc/lua-unwind.patch` then shows `inner ()`, `outer ()`
and `main chunk ()` at their `app.lua` lines. The tests are
`lua_call_native_*` and `cross_lua_backtrace`, the latter registered when
`-DLINKPY_UNWIND_LUA_INTERP` (by default the `contrib/lua` build) has the
entry point.

## Strings and byte buffers inside by-value structs

Two more member kinds cross inside a by-value struct, on top of scalars and
nested structs:

* **`char *` / `const char *` fields** arrive in Python as `str` (`NULL` →
  `None`), the mapping a top-level `char *` argument already had. This is the
  C → Python direction only; a `char *` coming *back* from Python would need an
  ownership story and is still rejected.
* **Fixed-size `char[N]` / `unsigned char[N]` fields** cross as `bytes` in both
  directions. C → Python the whole array arrives (a `bytes` of length N; a
  length field of the struct's own says how much of it means anything), so
  embedded NULs survive, which a `char *` could never carry. Python → C a
  `bytes`/`bytearray` of at most N bytes is copied in and the remainder stays
  zero, so a `char[N]` comes back NUL-terminated for C. The DWARF reader renders
  the member as `elem name[N]` in the emitted struct definition.

This is what lets variable-length data (an HTTP body, a block of headers) cross
a by-value boundary: a struct with an array of a fixed capacity plus a length.
See the `python_bytes_array` and `python_str_field` tests.

## Returning unions and functions

A Python function can return one of several kinds of value to C. C declares
them as a *tagged struct*, an enum and a union, and LinkPy fills it from the
type of the Python value:

```c
#include <stddef.h>
#include "linkpy.h"      /* linker/include */

struct chunk {
    enum { CHUNK_ERROR, CHUNK_DATA, CHUNK_END } kind;
    union { struct { unsigned char *data; size_t len; } data; } u;
};
struct response {
    enum { RESPONSE_ERROR, RESPONSE_BYTES, RESPONSE_ITER } kind;
    union {
        struct { unsigned char *data; size_t len; } body;
        struct chunk (*next)(void);
    } u;
};
extern struct response respond(int req);
```

`respond` may return `bytes`, or a list, a generator or any other iterable of
`bytes`, with nothing converted in Python.

**The tag** goes by position, not by name: 0 is the error, 1 to N are the arms
in order, and N+1, if declared, means no value (Python returned `None`, or an
iteration ended).

**The arms**, at most one of each kind:

| Arm | Python value |
|---|---|
| struct of a `char` / `unsigned char` pointer and an integer, in that order | `bytes` |
| the same with a `linkpy_latin1` pointer, such as `linkpy_str` | `str`, as Latin-1, or `bytes` |
| the same with a `linkpy_utf8` pointer | `str`, as UTF-8 |
| function pointer without parameters | an iterable, else a callable |
| function pointer with parameters | a callable |
| integer or enum, floating-point number, `_Bool` | `int`, `float`, `bool` |

**Bytes and text** are copied to a `malloc()`ed buffer, which C must `free()`, also when
the length is 0. With a pointer to `const` nothing is copied: C reads the data in
Python's own object, which stays until C gives the pointer to `linkpy_release`, once for
each time it got it. That address is inside the object, so it is not for `free()`.

**A function pointer** made from an iterable gives one item per call, then "no
value" for good, so its return type must be a tagged struct that declares that
tag. An item that is `None` is an error, not the end. C calls
`linkpy_release(pointer)` once when done with it, early or not: that calls the
Python object's `close()` if it has one, and drops it. The pointer can be called
from any thread.

**Errors.** For a function that returns a tagged struct, any exception
(`SystemExit` too), a value no arm takes and a number that does not fit are
printed on stderr and give the error tag. An object that was returned but could
not be converted gets its `close()` called, as C has no pointer to release.
Other functions behave as before: an exception in a non-void one ends the
process.

**What is refused**, when the library is loaded or prelinked, with the reason:
a union outside a tagged struct, a tag that does not match the
arms, two arms for the same kind of value in a returned one, a bit-field, a packed or
over-aligned struct. The Lua side, VM hosts and the
uniqtype mode do not support tagged structs.

Function pointers from Python need libffi: a `LINKSTUB_BUILD_CMD` written by hand must
link `-lffi`, or the program stops with `undefined symbol: ffi_...`. A linkstub
without them does not load libffi. See the
`python_tagged_return`, `python_iter_return` and `python_wsgi_return` tests.

## Passing text, lists, dicts and tagged structs to Python

Besides numbers, strings and structs, C can pass these by value, as arguments of
a Python function and as results of a C function called from Python:

| C | Python |
|---|---|
| struct of a `linkpy_latin1 *` and an integer; `linkpy_str` in `linkpy.h` is one | `str`, from Latin-1 |
| the same with a `linkpy_utf8 *` | `str`, from UTF-8; bytes that are none become U+FFFD |
| struct of an `unsigned char *` and an integer | `bytes` |
| struct of a pointer to structs and an integer | `list` |
| the same with a `linkpy_dict_len`, the structs being of exactly `key` and `value` | `dict` |
| tagged struct (above) | the arm its tag names; `None` for no value |
| struct of members named `_0`, `_1`, ... in order | `tuple`, also as the result of a Python function |
| `linkpy_object` | the object; `None` for NULL |

```c
#include "linkpy.h"      /* linker/include */

struct text  { const linkpy_latin1 *data; size_t len; };
struct entry { struct text key; struct text value; };
struct table { const struct entry *items; linkpy_dict_len len; };
extern int configure(struct table options);      /* def configure(options): options["a"] */
```

They can be in each other and in other structs. **A pointer and its length** need no
struct of their own: with a length of the type `linkpy_len` right after the pointer, two
members of a struct, or two parameters of a C function, are one value in Python. The
value has the pointer's name.

```c
struct message { int id; const unsigned char *body; linkpy_len len; };     /* message.body, bytes */
long (*write)(void *self, const unsigned char *data, linkpy_len len);      /* write(data) */
```

Python gets copies. If a key comes
twice, the last one counts. A NULL pointer is fine if the length is 0. In this
direction the arms of a tagged struct may be of any type Python can take, also
several of the same.

A value that cannot be converted, such as a tag that is the error, is reported
with its place (`argument 1, item 3, member 'value': its tag is the error`). A
function that returns a tagged struct then gives the error tag; others end the
process.

**Memory** of an argument stays C's. In the *result* of a C function called from
Python, `const` decides: data that is not `const` is given to LinkPy, which calls
`free()` on it, on the items' data first and then on the array; `const` data is
only copied. A `char *` is never freed.

## Passing C functions to Python

C can pass a function to Python as an argument. It is declared with the data it
belongs to, as a struct of a function pointer and a `void *`, in that order. The
function takes the `void *` as its first parameter:

```c
struct bytes { const unsigned char *data; size_t len; };
struct writer {
    void (*fn)(void *self, struct bytes data);
    void *self;
};
extern int respond(int req, struct writer write);
```

In Python, `write` is an ordinary callable: `write(b"data")` calls
`fn(self, data)`. Its name is the struct's. If `fn` is NULL, Python gets `None`.
Python may keep the callable and call it later or from another thread, so
whatever `self` points to must live as long as Python can call it. For a block of the
heap Python can see to that: declared as `linkpy_self self` instead of `void *self`, the
block lives as long as Python has the function, and C calls `free()` on it as soon as it is
done with it. This needs the `allocs` extension of pycallocs, and the program run under
liballocs, whose `free()` lets go of a block that is held and leaves it. The hold is on the
memory only: what C keeps there, such as Python objects, it releases before. A compiler
leaves out what is written to a block right before `free()`, so that the functions would
still see the old values; `-fno-builtin-free`, or a call of `free()` in another file, prevents it.

**Several functions** before one `void *self` arrive as an object with methods of
the members' names:

```c
struct input {
    struct data (*read)(void *self, const ssize_t *size);
    struct line (*next)(void *self);
    void *self;
};
```

`input.read()` and `input.read(10)` both work. A function named `next` that takes
only `self` and returns a tagged struct with a no-value tag is not a method: it
makes the object an iterator, which ends when there is no value. None of the
functions may be NULL.

**Arguments** are positional. Their C type decides what Python may pass:

| C parameter | Python value |
|---|---|
| integer or enum, floating-point number, `_Bool` | `int`, `float` or `int`, `bool` |
| `const char *` | `str`, as UTF-8 without NUL characters, or `None` for NULL |
| struct of a `const char *` or `const unsigned char *` and an integer | `bytes` or `bytearray` |
| the same with `const linkpy_latin1 *` | `str`, as Latin-1, `bytes` or `bytearray` |
| the same with `const linkpy_utf8 *` | `str`, as UTF-8 |
| struct of a pointer to structs and an integer | list, tuple or other iterable, but no text, bytes or dict, of what each struct takes |
| any other struct | tuple with one item per member, object with the members as attributes, or `dict` with them as keys |
| struct with the members `_0`, `_1`, ... | the same tuple, or a list |
| pointer to a `const` number of more than one byte, or to a `const _Bool` | as the number |
| `linkpy_object` | anything; NULL for `None` |

**A `dict` for a struct** may have other keys as well, and may leave some out: a member
that is a pointer to `const` (a number, `char` or struct) or a `linkpy_object` is NULL if
its key is missing or `None`. All other keys must be there.

```c
struct message { linkpy_str type; const int *status; const struct bytes *body; };
void (*send)(void *self, struct message m);     /* send({"type": "start", "status": 200}) */
```

`linkpy_latin1`, `linkpy_utf8` and `linkpy_object` are in `linkpy.h`. C can give a
`linkpy_object` back to Python while it has it, and as the result of the function in
which it released it. `linkpy_object` arguments and pointers to numbers may be
left out at the end, and are then NULL. What C gets is only valid until it
returns, and is not C's to free.

An argument of the wrong type is a `TypeError` that says where it is
(`writer() argument 1: expected bytes, not str`), a number that does not fit an
`OverflowError`, text that cannot be encoded a `UnicodeEncodeError`, and a `str`
with a NUL character for a `const char *` a `ValueError`. C is not called then.

**The result** becomes a Python value as an argument of a Python function does,
also a list, a dict or another function with its `void *`.

**Errors.** C reports one with `linkpy_raise("message")` and returns anything.
Python gets a `RuntimeError` instead of the result, which is dropped unread: C
frees what it allocated before raising. A tagged result with the error tag is a
`RuntimeError` too.

The GIL is held while the C function runs.

**What is refused**, when the library is loaded or prelinked, with the reason: a
function pointer without its `void *`, one returned outside a tagged struct, a
variadic one, and arguments and results of other types, among them dicts and
tagged structs as arguments. The Lua side, VM hosts and the uniqtype mode do
not support functions. See the `python_callback`, `python_object` and `python_wsgi_return` tests.

## Passing structs by reference

A struct in a declaration is copied. A *pointer* to one gives Python the struct itself,
as a proxy on C's memory: nothing is copied, and Python can change C's numbers. This
works for the functions that `dlsym` and `linkpy_cast` give (below) and for those that Python
returns:

```c
struct item    { linkpy_str key; linkpy_str value; };
struct environ { const struct item *items; linkpy_dict_len len; };
struct request { int status; const struct environ *environ; };

typedef struct reply handler(struct request *request);
```

```python
def application(request):
    if request.environ["METHOD"] == "GET":
        request.status = 200            # C sees it
```

What each struct is to Python is the same as by value:

| C | by value | by reference |
|---|---|---|
| text | `str` | a proxy that is a `str` to `isinstance` |
| bytes | `bytes` | a proxy that is `bytes` to `isinstance`, with a `memoryview` of its own |
| list | `list` | a proxy that reads C's array |
| dict | `dict` | a proxy that is a `dict` to `isinstance`; what Python adds, replaces or deletes is its own, and C does not see it |
| any other struct | object with attributes | a proxy with its members as attributes and in square brackets: `p.x`, `p["x"]` |
| tagged struct, tuple, function, object of functions | the value, tuple, callable or object | the same; structs in them are proxies |

In memory that is lent, pointers to structs are followed at any depth, and NULL is
`None`. Integers, floating-point numbers and `_Bool`s can be assigned; enums and all other
members cannot. Nothing can be written through a pointer to `const`, but `const` on a
member itself has no effect. A pointer with its `linkpy_len` as parameters is by reference
too.

**What proxies are refused by.** Python code can use them as the real thing. Python's own
C code often wants a real `str`: `",".join([text])`, `re.match(pattern, text)`,
`json.dumps(text)` and `text in "a real str"` raise `TypeError`, and need `str(text)`. C
functions that LinkPy passes to Python take proxies like the real thing.

**How long memory lives.** During the call Python reads C's memory. If Python still has a
proxy when the call returns, the memory it is on stays, even if C frees it: heap memory is
held, and other memory, on C's stack say, is copied. Nothing is copied or held for a call
of which Python keeps nothing.

**C gives memory away.** A C function called from Python may return a plain
`unsigned char *`, also as an item of a list or an arm. That block is Python's then: C must
not free it. Its length is the size that was allocated, and NULL is `None`.

```c
unsigned char *(*read)(void *self, const long *size);       /* input.read(10) */
```

**And gets it back.** Where Python may pass or return `bytes` or `str`, it can also give
such a proxy. C then gets the address of its own memory, until `linkpy_release` if Python
returned it.

**Needs** the `allocs` extension of pycallocs on Python's path, the program run under
liballocs, and for plain structs and dicts liballocs' metadata of the program, which is
built from its debugging information. Without them the call fails:
`argument 1: by reference needs the allocs module of pycallocs, run under liballocs`.
Programs without such pointers need none of this. A pointer to a struct in an ordinary
`extern` function is the older proxy of pycallocs, as before.

**What is refused**, when the library is loaded or prelinked, with the reason: a pointer to
a struct that is not defined, has no name (`typedef struct { ... } request;`), comes from a
system header or has a member Python cannot take; a pointer to a `volatile` struct; a
pointer to a struct as the result of a C function, and one inside a struct passed by value.
In a function that Python returns, such a pointer is an address instead, as before. The Lua side, VM hosts
and the uniqtype mode do not support this. See the `python_by_reference` test.

### C compiled by Alaska

Alaska's compiler makes pointers to the heap *handles*, and moves and frees the objects
itself. LinkPy then works with the handles, by value and by reference; what Python keeps
follows the object. Three things are to be known:

* In a library loaded with `dlopen`, `pthread_create` is the C library's, and Alaska does
  not see the thread start. It must call `alaska_join_thread()` before it calls Python.
  LinkPy does this for Python's own threads.
* An `extern` function that is given structs from the heap, or a `linkpy_self`, should be declared
  `LINKPY_TAKES_HANDLES`, as described for generated headers.
* A block of 65 535 bytes or more is no handle and is not collected. A body that large is
  freed with its proxy. An array of structs that large is not freed.

## Opening Python modules with `dlopen`

The functions above are fixed when the program is built. A module or function
whose name is only known at run time, from a configuration file say, is opened as
a library is. Like a library, the module comes with a header:

```c
/* server.py.h, a stub header of the program */
#include "linkpy_dlfcn.h"        /* linker/include; instead of <dlfcn.h> */
typedef struct reply handler(struct request r);

/* wsgi.py.h, the header of the module wsgi.py */
#include "server.py.h"
extern handler application;      /* or a prototype, with or without extern */

/* server.c */
void *module = dlopen("wsgi.py", RTLD_NOW);
handler *application = dlsym(module, "application");

if (application == NULL)
    fprintf(stderr, "%s\n", dlerror());
```

The module's header becomes its *type library*, which `dlopen` finds beside the module:

```text
linkpytypes -I <server.py.h's directory> -I linker/include wsgi.py.h -o wsgi.py-types.so
```

`linkpytypes` compiles the header as `pystubgen` and the C compiler (`$CC`, else `cc`) do
a stub header, and reads the types from the DWARF. CMake projects use `linkpy_types()`
(`linkstub.cmake`). Python needs none of this, and an ordinary import of the module
ignores it. A module with type hints may not need a header, see "Types from type hints".

| | |
|---|---|
| `dlopen("shop.web.py", flags)` | imports the module `shop.web`, starting Python if needed, and loads its type library |
| `dlsym(handle, name)` | the attribute `name` of a module, or of anything else LinkPy gave C |
| `linkpy_cast(symbol, type)` | a C function of that type that calls the symbol, whatever its header says |
| `dlclose(module)` | gives the module back; it stays imported |
| `dlerror()` | why the last of these failed on this thread, such as `ModuleNotFoundError: No module named 'wsgi'`; NULL the second time |

Names that do not end in `.py` and handles that are not LinkPy's go to the C
library's functions as before. A Python module is named as in `import`, not by a
path, and is looked up on `sys.path`.

**The flags** say what happens without types:

| | `RTLD_NOW` | `RTLD_LAZY` |
|---|---|---|
| the module has no types | `dlopen` fails | it opens |
| a function of the module that is not declared | `dlsym` gives NULL | a function to be cast |

A module that is open both ways follows `RTLD_NOW` until its last `dlclose`. The rule is
for names in modules: what is looked up on other objects is as with `RTLD_LAZY`.

**The type** in the module's header has to be the type of one of the program's typedefs:
the same parameters and result, with the same structs, member for member, and the same
types of `linkpy.h`. The typedefs' names do not matter. For another type `dlsym` gives NULL, and
`dlerror()` says whether the program has no such typedef, or one with a struct that differs, as
when the library was made with an older header of the program's. The parameters can be all that C can pass to Python (above and below). The result
is what a function pointer returned by Python can have, or a `linkpy_object`, which
is NULL after an exception, a function pointer or a pointer to a struct of functions.

**Types from type hints.** For a module without a header beside it, `linkpytypes` reads
the hints:

```text
linkpytypes -I <the program's headers> -I linker/include wsgi.py -o wsgi.py-types.so
```

A hint does not say how C stores the value, so the program says that once, in a header
with the name of the Python module that defines the hint. An import becomes an include:

```c
/* wsgiref.types.py.h, a header of the program */
#include "server.py.h"
typedef handler WSGIApplication;
```

```python
from wsgiref.types import WSGIApplication

application: WSGIApplication = make_application()     # extern WSGIApplication application;
```

| In the module | Its type in C |
|---|---|
| a variable or a parameter with a hint from another module | the typedef of that name in the program's `<module>.py.h` |
| `def make() -> WSGIApplication` | a function that returns a pointer to one |
| parameters and results that are `int`, `float`, `bool` | `int`, `double`, `bool` |
| `str`, as a parameter only | `const char *` |
| a class of the module whose members have hints, with bases like it or none | a struct of its name, by value |
| a function whose hints are those of a `Callable` that a module of its hints defines | the typedef of that `Callable` |

The last one is for functions such as `def application(environ: WSGIEnvironment,
start_response: StartResponse) -> Iterable[bytes]`: `wsgiref.types` defines `WSGIApplication`
as exactly this. Aliases count as what they stand for, and an `async def` without `yield`
as a function that returns an `Awaitable`.

Neither the module nor those it imports are run. The source of the latter is looked up beside the
module, or beside the package it is in, and on the path of the interpreter that LinkPy was built
for (`LINKPY_PYTHON` names another). A decorator is taken to keep the type that the hints say, as
is `f = wrap(f)`. Of `if TYPE_CHECKING:` that branch counts; a function that another condition
defines with other hints has no type. Relative imports are not followed.

A function without such a type is left out, as is a name that C or a header of the program uses
for something else, and `linkpytypes` says why. A variable whose hint is of no module with a
header is data, and left out without a word if something else is left. If nothing is, `linkpytypes`
fails. `--print` shows the header that it made.

**A function that returns a function** gives C a pointer to call, until `linkpy_release`,
which does not call the Python function's `close()`. It is NULL after an exception. If the
result cannot be called, calling the pointer is a `TypeError` in Python.

```c
typedef handler *factory(const char *name);
```

**An object with methods** comes to C as a struct of function pointers with the names of
its attributes. Such a struct can be a name of a module, whose address `dlsym` gives as for any
variable, or the result of a function:

```c
struct counter { int (*add)(int n); int (*value)(void); };
extern struct counter counter;                       /* counter = Counter(0) */
extern struct counter *make(int start);              /* def make(start): return Counter(start) */

struct counter *c = dlsym(module, "counter");
c->add(2);
```

The struct is defined in a header of the program, which also has to use it: with a name of a
module, as above, or a function that returns it, as `typedef struct counter *new_counter(int start);`.

The functions belong to the object. Those of a class take the object first, as in Python. All
are looked up when C gets the struct: if one is missing or cannot be called, C gets NULL, and `dlerror()` names
it. The struct is the object to LinkPy: C can pass it to Python as a `linkpy_object` and look up other
attributes with `dlsym`. One that a function returned is C's until `linkpy_release`, which
ends its functions too. Each has its own functions, so an object that C gets often
and uses once is better a `linkpy_object`, with the methods taken from its class.

**Modules without a header of their own**, such as those of the standard library, can be
declared in the program's stub headers, in a file with the module's name:

```c
/* math.py.h, a stub header of the program */
#include "server.py.h"           /* typedef int of_two(int a, int b); */
extern of_two gcd;
```

With a typedef's name, this is only a type for `dlsym`: nothing is linked, and nothing checked when the
program is loaded. A prototype in the program's stub headers is still a function to link. If the
module has a type library, that counts instead. C has one meaning for a name, so a name
that an included header declares, as `<string.h>` does `index`, cannot be declared again. The C files
of the program need not include `math.py.h`; one that does cannot use `gcd` for something else.

**Without a type**, a function's symbol is one to cast. Called as it is, it says that it has no type
and aborts. `linkpy_cast` takes a typedef of a function type in a stub header and
makes a function of it, also from a symbol that has a type. One symbol can be cast to several types.

**Other values** are a `linkpy_object`: `dlsym(module, "settings")`. C can look up
their attributes with `dlsym`, cast them if they can be called, and pass them to
Python. So `dlsym(dlsym(sys, "path"), "insert")` is `sys.path.insert`. `None` is an
object too, not NULL.

**A failure carries on.** Until `dlerror` is called, `dlsym` and `linkpy_cast` of
the NULL that a failed one returned fail as well, and keep its error. One check at
the end is enough. An exception raised by a module being imported is also printed,
with its traceback.

**Lifetimes.** What `dlsym` found is valid as long as what it was looked up in:
a module until its `dlclose` (one for each `dlopen`), an object that a function
returned until its `linkpy_release`, an argument of a C function until that returns.
A function made by `linkpy_cast` is valid until its own `linkpy_release`, even if the
module is closed. That does not call the Python function's `close()`.

**A home for Python.** `linkpy_python_home(path)`, called before anything else of
LinkPy's, has the interpreter use a virtual environment (a directory with a
`pyvenv.cfg`) or another installation of the same version. It is then isolated:
`PYTHONPATH` and the like are ignored. If Python cannot start from there, the first
`dlopen` of a module fails and `dlerror()` has the reason; if an `extern` function is called
first, the program ends with status 1 and prints it. Once Python runs the function
returns -1. The check of `extern` functions when the library is loaded does not know of
this home: if their modules are in a virtual environment, set
`LINKPY_PYTHON=<it>/bin/python`.

A stub header may have only typedefs and names for `dlsym`. When the library is loaded or prelinked,
LinkPy refuses a typedef with a type it cannot pass, and two of the same name for
different types. Headers that do not include `linkpy_dlfcn.h` are not affected.
This needs libffi, as above. Lua, VM hosts and the uniqtype mode do not support it.
See the `python_typed_dlsym`, `python_method_structs`, `python_dlfcn` and `python_home` tests.

## Hosting in a long-running program

Three behaviours exist for hosts such as servers that load an init library
and then configure things before calling into it:

* **The interpreter starts at the first call**, not when the linkstub is
  loaded (`ensure_vm` in `template.cpp`), so a host may set `PYTHONPATH` or
  other interpreter settings between loading the library and the first call
  (`python_env_after_load`, which turns the link-time check off, see below).
  The Lua state does the same (`ensure_vm` in `template_lua.cpp`), so a host
  may set `LUA_PATH` late (`lua_env_after_load`).
* **The init library's directory is on the module search path**, like `src`:
  a language module can keep its Python half next to its `libinit.so`, with
  no `PYTHONPATH` to set and none to lose when the host replaces the
  environment (`python_init_lib_dir`). The auditor emits the directory into the
  linkstub as `LINKPY_INIT_LIB_DIR`. A Lua module's half is found there too,
  after the defaults (`dir/?.lua`, `dir/?/init.lua`, `dir/?.so`), by the
  link-time check as by the linkstub (`lua_init_lib_dir`).
* **The auditor reads its settings from a snapshot taken at process start.**
  The auditor lives in its own link-map namespace with its own libc, whose
  `environ` keeps pointing at the original environment block; a host that
  reuses that block for its process title would leave `getenv` there reading
  garbage. `la_version` copies the block into static storage (no heap: the
  host's runtime is not up yet) and `linkpy_getenv` serves it
  (`python_environ_moved`). The JIT compiler gets that environment explicitly,
  minus `LD_AUDIT`/`LD_DEBUG`/`LD_PRELOAD`.

## Quiet by default, the GIL, and the linkstub cache

* **Quiet.** Neither the auditor nor the linkstub prints anything unless asked:
  `-DLINKPY_DEBUG=ON` at configure time for the tools, `-DDEBUG` in
  `LINKSTUB_BUILD_CMD` for the runtime linkstub. The JIT compiler's diagnostics
  stay visible either way (`python_simple_divide` asserts on the silence).
* **Missing functions.** Every start, linkstub cache hit or not, the auditor
  checks that each stub's Python module imports and defines its function. A
  missing one refuses the load: one line per missing `module.function`, naming
  the stub's definition and why (no such module, no such function, an exception
  at import), then the module search path, then the process exits with status 1
  before `main` runs (or before the `dlopen` returns), with nothing compiled or
  cached (`python_missing_function`, `python_missing_function_dlopen`,
  `python_missing_function_warm`). The check runs in a child process, the
  interpreter `PYTHON` names at configure time (`LINKPY_PYTHON` names another),
  with the captured environment minus `LD_AUDIT`/`LD_DEBUG`/`LD_PRELOAD` and the
  search path the linkstub's interpreter gets: `PYTHONPATH`, the defaults, `src`
  and the init library's directory, not the working directory
  (`python_missing_function_cwd`). `audit.so` carries no Python of its own:
  the process has one interpreter, the linkstub's. A check that cannot finish
  (the interpreter does not run) refuses the load as well. A Lua callee is
  checked the same way by `audit_lua.so`, in a Lua state of its own made for the
  check and closed after it, which finds modules as the linkstub's state does
  (`src/?.lua`, `src/?/init.lua`, `./?.lua`, then `LUA_PATH`/`LUA_CPATH` as the
  process started with them, or the defaults: `lua_environ_moved`), with
  `print` and `io.write` discarded (`lua_missing_function`,
  `lua_missing_function_dlopen`, `lua_missing_function_warm`). A host that makes
  its modules reachable only after loading the init library sets
  `LINKPY_CHECK=0` and meets a missing function at its first call instead.
* **Check cache.** A passing check is recorded beside the linkstubs, in
  `<key>.check`, keyed by the interpreter (path, size and modification time),
  the `PYTHON*` variables and `HOME`, the working directory, the search path
  entries the auditor adds and the checked `module.function` pairs. The record
  lists every module the check imported (path, size and modification time) and
  every directory searched for each before the one it was found in
  (modification time, or that it did not exist). A start that stats them all
  unchanged runs no interpreter; any change, a module that now shadows one of
  them included, runs the check again (`python_check_cache`). A failed check is
  never recorded. Records get the linkstubs' ownership checks;
  `LINKPY_CHECK_CACHE=0` bypasses them. A Lua check is recorded the same way,
  keyed by the Lua release, the search path the check's state ended up with, the
  working directory and the checked pairs; its record lists each module the
  check loaded as `package.searchpath` finds it (the file, and the directory of
  every template tried before it), so an unchanged program runs no module code in
  the auditor; a module loaded through `package.preload` or a searcher of its own
  is checked on every start (`lua_check_cache`).
* **Signals.** The interpreter is started with `Py_InitializeEx(0)`: Python's
  signal handlers are not installed in the host (`python_no_signal_handlers`).
* **GIL.** Once the embedded interpreter is up, the linkstub parks the GIL
  (`PyEval_SaveThread`); every trampoline takes it for the duration of its call
  (`GilGuard` in `pycpputils.hpp`). A long-running C host therefore lets Python
  threads an application started keep running between calls
  (`python_gil_release`).
  A thread that calls into Python keeps its `threading.local` data until it ends
  (`python_thread_local`).
* **Cache.** The compiled `liblinkstub.so` is cached under
  `$LINKPY_CACHE_DIR` (empty disables), else `$XDG_CACHE_HOME/linkpy`, else
  `~/.cache/linkpy`, else (no or unwritable `HOME`, as for a service)
  `$TMPDIR/linkpy-cache-<uid>`, keyed by a SHA-256 of the auditor's build-id
  (its binary's contents when it carries none, which every start then hashes
  and warns about: `python_no_build_id`), the template(s), the stub
  library's DWARF, the build command and the init library's directory. An entry is only loaded when it, its directory and the
  cache directory are owned by the current user (or root) and not writable by
  group or others (`python_linkstub_cache_untrusted`); a failed store prints
  one line and the process compiles its own. The key also covers every source
  file and `-I` header directory named in the build command and the compiler
  binary: files up to 64 KiB by content, larger ones (libraries) by path, size
  and modification time, as the compiler binary is
  (`python_linkstub_cache_bigfile`); entries untouched for 30 days are evicted
  when a new one is stored;
  processes starting together on a cold cache share one compile through a
  lock on the key (`python_linkstub_cache_key`, `python_linkstub_cache_concurrent`).
  Build the runtime linkstub with `-O2`: it is on the host's request path.
* **Compile time (cache miss).** The build writes what does not change from
  stub to stub ahead of time (`linkstub.cmake`): the marshallers as objects
  (`build/linkstub/pycpputils.cpp.o`, `luacpputils.cpp.o`) and, per flavour
  (`py`, `lua`, `cross`), a precompiled header of what every generated
  `linkstub.cpp` includes (`build/linkstub/<flavour>/linkstub_pch.hpp`, from
  `cpython/linkstub_pch.hpp` and `lua/linkstub_pch.hpp`), both with the JIT
  compile's own flags. `linkstub_build_cmd()` writes the command that uses them:
  `-include` the header, link the objects. A compile then parses only the
  generated code and instantiates its templates: 0.24–0.7 s for the test stubs
  instead of 1–2.8 s (`tests/linker/bench/stub_compile.py` measures it). GCC
  skips a precompiled header whose options differ from the compile's (adding
  `-DDEBUG`, say) and parses the headers instead, saying so on stderr
  (`-Winvalid-pch`); `*_linkstub_pch` assert that the default commands use it.
  A Lua host built against other headers (the `contrib/lua` fork) cannot use
  either part and compiles the sources (with `-DLUA_USE_LIBALLOCS` for its
  by-reference fast path, see above). The objects are keyed in the cache by
  path, size and modification time, so a rebuild of them is a cache miss.
* **`src`.** The `src` directory next to the working directory is searched for
  modules only when it exists, as an absolute path (`python_no_src_dir`).
* **First call from several threads.** The interpreter starts once
  (`std::call_once`); the thread that started it is the one that finalises it
  at exit (`python_concurrent_first_call`). An oversized environment entry is
  skipped with a note rather than cutting the snapshot short (`python_environ_huge`). A second process with the
  same inputs (a forked app server, a restarted test) loads the cached file and
  never runs the compiler (`python_linkstub_cache`).

## Benchmarks

Two fixtures under `tests/linker/cpython/` measure what a call costs and run as
ordinary tests (they pass on exit code): `python_bench_divide` is the fixed cost
of one trampoline call (two ints in, a float out), `python_bench_structs` the
by-value structs carrying fixed-capacity arrays in both directions (a 64 KiB
`chunk` in and out, a 32 KiB header block with a nested struct out) and a flat
struct of strings as an argument. `ctest -R python_bench -V` prints one
`bench <shape>: <µs> us/call` line per shape; `LINKPY_BENCH_CALLS` sets the
iteration count. Numbers depend on the machine and on the `-O` level of
`LINKSTUB_BUILD_CMD`, so compare runs made the same way, pinned to one core.
The drivers under `tests/linker/bench/` do that: instructions per call under
callgrind, interleaved timing rounds, a profiled cache-hit start, the JIT
compile of a cache miss phase by phase (`stub_compile.py`), and NGINX Unit end
to end against upstream or another LinkPy tree (see its README).

From a Lua host, `tests/linker/bench/cross_bench.py` times one call into
Python through each route there is: a bridge written by hand, cffi, lupa, and
the linkstub by value, by reference, and by reference from the `contrib/lua`
fork. Its fixtures are the `cross_bench_lua_py*` and `bench_lua_py_*` tests;
the same README says how to read the table it writes.

## Uniqtype mode (no compiler)

An opt-in second way to build a stub library, for all four routes (C→Python,
C→Lua, a Python host calling Lua, a Lua host calling Python). Its trampolines
are libffi closures, and each one is typed at load time by the liballocs
runtime (`__liballocs_get_alloc_type` on the stub function). Values are
converted by generic code that walks the uniqtypes. There is no auditor, no
`LD_AUDIT`, no JIT compile and no linkstub cache, so a cold start costs what
a warm one does. The JIT path stays the default and does not change.

**Enabling it.** Configure with `-DLINKPY_UNIQTYPE=ON` (default `OFF`; with it
off, nothing of the mode is built or registered). It needs a built liballocs
(`LINKPY_LIBALLOCS_DIR`, with `allocscc` at `LINKPY_ALLOCSCC`), libffi, and
Python 3.13 or later (configure refuses an older one). It builds the callee
runtimes `liblinkpy_uq_py.so` and `liblinkpy_uq_lua.so`, and the host modules
`_linkpy_uq` (Python, in `<build>/uniqtype/python`) and `linkpy_uq` (Lua, in
`<build>/uniqtype/lua`).

**A stub library.** `pystubgen --uniqtype <include>/ <gen>/` writes one
`<mod>.<lang>.c` per header and a `linkpy_uq_init.c`. allocscc builds them with
`-std=gnu11 -g -O0 -gdwarf-2 -gstrict-dwarf -fPIC -shared`, linking
`linkpy_uq_py` or `linkpy_uq_lua`, with `META_BASE=<dir>` so that the
library's `-meta.so` (its uniqtypes) is written there and not to
`/usr/lib/meta`. `linkpy_uq_stublib` in `tests/linker/tests.cmake` does all of
this. The DWARF 2 flags work around struct members at offsets of 64 KiB or
more, which DWARF 4 encodes in a form liballocs' `dwarftypes` drops. The fix
(difcsi/libdwarfpp#4) is pinned since dev b306aa0; the flags stay until a build
without them is verified. A C program that links a stub library is linked by the C++ driver
(g++-16): the runtime needs that compiler's `libgcc_s`, and the system C
driver's directory shadows it at link time. Build the program as PIE, or its
own PLT entry becomes the stub's address, which liballocs has no type for.

**Running it.** Run the program under the liballocs preload, as the
by-reference routes do: `LD_PRELOAD=<liballocs>/lib/liballocs_preload.so`
(plus the base-types provider), `LD_LIBRARY_PATH=<liballocs>/lib`,
`META_BASE=<the directory given at build time>` and
`GLIBC_TUNABLES=glibc.rtld.optional_static_tls=524288`. Without the preload
there are no types, and the library refuses to load:

```text
linkpy: ERROR: <module>.<name>: no liballocs type for this function; run with LD_PRELOAD=<liballocs>/lib/liballocs_preload.so
```

A VM host's `linkpy.load` checks for the preload before it loads the library,
and raises the same refusal (`linkpy: ERROR: <path>: no liballocs type for its
functions; ...`), so the interpreter goes on.

A VM host loads the library with `linkpy.load` as before. `linkpy.load`
recognises a uniqtype-mode library by its `linkpy_uniqtype_mode` symbol and
hands it to `_linkpy_uq` (on `PYTHONPATH`) or `linkpy_uq` (on `LUA_CPATH`),
which opens it `RTLD_LOCAL` and makes it global only once it has been
accepted. A host refuses a callee in its own language, as the auditor refuses
a same-language linkstub, with a host's wording: `linkpy: ERROR: <path>: the
host language matches the callee language (<lang>); a same-language stub
library would alias two interpreters in one process`.
The link-time check (each foreign function exists) runs at load, with the
JIT path's code and cache, unless `LINKPY_CHECK=0`.

**When it refuses.** The failure always names the function and the type.
- **Refused types**, at load:
  - unions, bit-fields and variadic functions;
  - pointer returns (`char *` included);
  - arrays other than `char[N]` and `unsigned char[N]`;
  - pointer members of a by-value struct (`char *` members are converted, as
    on the JIT path);
  - in a cross-language call, pointer parameters unless `LINKPY_CROSS_BYREF=1`.
- **A start-up (`DT_NEEDED`) library** that is refused exits 1 at load.
- **A `dlopen()`ed library** whose types liballocs already has is bound in its
  constructor. A refusal is recorded there, not acted on, as the constructor
  must not exit inside a `dlopen`. `linkpy.load` reports it through
  `linkpy_uq_bind_pending_for(handle, buf, n)` and raises it: `ImportError` in
  Python, `error()` in Lua. A C program can call `linkpy_uq_bind_pending(buf,
  n)` after its `dlopen` to get the same text. If it does not, its first call
  into the library aborts with that text.
- **No type yet.** When liballocs has no type for a library when its
  constructor runs, the library is bound at its first call instead, with one
  warning per library: `linkpy: WARNING: <lib>: binding at the first call, not
  at load: liballocs had no type for it when its constructor ran; ...`.
  `LINKPY_UQ_FORCE_LAZY=1` forces this path for every `dlopen()`ed library,
  and its warning says so. A host's `linkpy.load` still binds it, and
  raises a refusal, before it returns. In a C program the refusal comes at the
  first call.

**Errors in a call.** The callee's error is printed (`PyErr_Print`, or the Lua
error object on stderr). A C host then aborts with `linkpy: ERROR:
<module>.<name>: <what failed>`. A VM host raises `RuntimeError(<same text>)`
in Python, or `error(<same text>)` in Lua.

**Where it differs from the JIT path.**
- A `uint64_t` crosses to and from Lua as its raw bits, Lua's own `lua_Integer`
  convention.
- Some integers that do not fit their C type are errors in both VMs, where the
  JIT path truncates them: an integer past the 64-bit range, a negative one for
  an unsigned type (in Lua only below 64 bits: a `uint64_t` takes Lua's
  negative integers as its bits), and a float outside the 64-bit range or NaN.
  Within the 64-bit range, a type narrower than 64 bits keeps the low bytes,
  as the JIT path does: Python's `2**40` crosses to an `int` as 0.
- An exception other than `AttributeError`, raised while reading a struct
  field's attribute, is kept and reported. It is not taken for a missing field.
- Uniqtypes fold `char` into `signed char` and drop `const`, so the two cannot
  be told apart. Enums carry no underlying type and are treated as `int`, as
  `ffitypes.c` does.
- A C program that `dlopen()`s a stub library `RTLD_GLOBAL` while other threads
  call into it can have one of them reach a still-unbound slot during the
  library's constructor, and abort. The hosts open `RTLD_LOCAL`.

What it costs against the JIT path, per route (start-up and instructions per
call), and which tests have uniqtype twins: `docs/LINKPY_UNIQTYPE_RESULTS_2026-12.md`.
`tests/linker/uniqtype/measure.py` takes the measurements.

## TODOS

* `pyhgen.py` covers scalars + by-value local-class structs; container/typing
  generics (`list`, `dict`, `Optional`, ...) are not mapped to C, only recognised in the
  definition of a named type. `pytypecheck.py`
  treats those (and unknown C scalars / opaque pointers) as unconstrained rather
  than checking them — the two should grow matching coverage.
