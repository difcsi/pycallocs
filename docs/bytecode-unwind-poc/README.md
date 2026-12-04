# Bytecode-keyed unwinding: proof of concept

Stephen Kell's proposal: use CPython-side code positions as the keys of DWARF
frame information, and give the shim through which Python calls native code a
hand-crafted "transition", so that an ordinary unwinder walks Python frames
instead of the interpreter's C frames.

With the patched CPython on the `bytecode-keyed-unwinding` branch of
`contrib/cpython`, **unmodified gdb 17.1** prints this when stopped in a C
function called from Python, with no gdb scripts and no help from the program:

```text
#0  c_function () at pyshim.c:39
#1  _PyUnwind_TransitionShim ()
#2  pyfoo () at demo.py:8
#3  pyfoo () at demo.py:7
#4  pyfoo () at demo.py:7
#5  gen () at demo.py:12
#6  pybar () at demo.py:16
#7  K.__init__ () at demo.py:23
#8  main () at demo.py:27
#9  <module> () at demo.py:30
#10 _PyEval_EvalFrame (...) at pycore_ceval.h:124
#11 _PyEval_Vector (...) at ceval.c:2450
 ...
#21 Py_RunMain () at main.c:772
#26 _start ()
```

With the patched gdb the Python frames appear below *any* native code the
interpreter runs, not only below such a call ([below](#python-frames-below-any-native-code)).

The same scheme works for Lua 5.5 ([below](#lua)).

Tested on CPython 3.15.0a2+ (53ec7c8fc0), x86-64 Linux, gcc 15, with the GIL
and no JIT, in an optimised (`-O3`) and a `--with-pydebug` (`-Og`) build. Work
of 2026-11-30.

## Running it

```sh
./cpython-build.sh        # exports the branch to ./build-cpython and builds it
                          # (a few minutes; CPYTHON_CONFIGURE_ARGS for variants)
./run.sh                  # the trace above
./run.sh call_native_split            # other transition styles, see pyshim.c
./run.sh call_native_cpython deep.py 400      # deep recursion
./synthetic/run.sh        # the mechanism alone, no CPython needed

./gdb-build.sh            # optional: the patched gdb 17.1, the contrib/gdb submodule
GDB="../../contrib/gdb/build-pycallocs/gdb/gdb --data-directory=../../contrib/gdb/build-pycallocs/gdb/data-directory" \
    ./run.sh call_native_cpython deep.py 20000
```

`cpython-build.sh` does not touch the submodule's working tree. Without the
branch, apply `cpython-code-arena.patch` to commit 53ec7c8fc0.

## How it works

Everything is in the patched CPython; `Include/internal/pycore_unwind.h` is
the place to start reading.

1. **Code objects live in an arena** (one allocation site in
   `Objects/codeobject.c`). A second range of the same size, the *shadow*,
   follows it. A Python frame's PC, as far as an unwinder is concerned, is
   `instr_ptr + arena size + 1`.
2. **One entry of frame information covers the shadow**
   (`Python/frame_unwind.c`). Its rules are DWARF expressions: `r12` carries
   the `_PyInterpreterFrame *`; the caller is `previous`, stepping over entry
   frames; the CFA is `rsp + 1`. They are written in assembler, with structure
   offsets supplied by the compiler, so there are no numbers to keep in step.
3. **The chain ends in a saved context.** Whoever enters the outermost
   interpreter loop of a thread saves, like a `jmp_buf`, a PC inside itself
   and the registers its own frame information is expressed in, and the loop
   keeps that beside its entry frame. At the end of the Python frames the
   rules hand it back, and the compiler's frame information takes over from
   there (frame 10 above).
4. **A transition frame diverts the unwinder.**
   `_Py_CallNativeFromPython(thunk, env)` calls through a small shim with a
   truthful `.eh_frame` and a `.debug_frame` whose return-address rule yields
   the calling Python frame's PC. gdb prefers `.debug_frame`; C++ exceptions
   and `backtrace()` use `.eh_frame` and are unaffected.
5. **Names and lines** are written by CPython itself: on entry to the
   interpreter loop and on the way into a transition it describes every code
   object created since the last time (a
   function entry and line-table rows each, keyed on shadow addresses) in a
   small ELF image and hands it to the debugger through the GDB JIT
   interface. That costs about 0.5 ms for the code objects of a bare
   interpreter, 2.5 ms after importing `json`, `decimal`, `argparse`,
   `unittest` and `asyncio`, and one comparison when nothing is new.

## Through linkpy

linkpy's generated Python-host bindings (`linkpy_wrap_<mod>_<fn>`, from
`linker/common/hostgen.cpp`) make their call into native code through
`linkpy::py::call_native` (`common/pycpputils.hpp`). That looks up
`_Py_CallNativeFromPython` once with `dlsym`: under the patched CPython the
call goes through the transition, under any other Python it is a plain call.

To see it, build the linker against the patched Python in a tree of its own,
so that `linker/dist` is left alone:

```sh
cmake -S linker -B /some/build -DPYTHON=$PWD/build-cpython/python \
      -DLINKPY_DIST_DIR=/some/dist -DLINKPY_BYREF_TESTS=OFF
cmake --build /some/build -j
(cd /some/build && ctest -R 'cross_py_backtrace|cross_py_calls_lua|python_call_native' -V)
```

`cross_py_backtrace` (`tests/linker/cross/check_py_backtrace.sh`) stops gdb in
a Lua-backed function called from nested Python functions and checks the
frames by name and line. It is only registered when the Python has the entry
point. What it sees:

```text
#0  divide (a=..., b=...) at linkstub.cpp:49
#1  operator() (__closure=...) at linkstub.cpp:76
#2  operator() (__closure=..., env=...) at pycpputils.hpp:538
#3  _FUN () at pycpputils.hpp:536
#4  _PyUnwind_TransitionShim ()
#5  inner () at app.py:13
#6  outer () at app.py:17
#7  <module> () at app.py:20
#8  _PyEval_EvalFrame (...) at pycore_ceval.h:124
```

Only the Python-host tests are meaningful in such a tree: an in-tree CPython
embedded in a C host cannot find its standard library, which fails the
C-host tests for unrelated reasons.

The entry point is not specific to linkpy. Called through ctypes
(`ctypes.pythonapi._Py_CallNativeFromPython`) it gives the same kind of trace.

## Lua

The Lua VM gets the same treatment in one new file, `lunwind.c`: the
`bytecode-keyed-unwinding` branch of `contrib/lua`, two commits on top of its
`liballocs` branch (`lua-unwind.patch` is the same two; the build is the
default, pristine one). `lua/lua-build.sh` builds it without touching the
submodule, `lua/run.sh` shows a trace:

```text
#0  c_function () at unwtest.c:11
#1  luaW_transitionshim ()
#2  luafoo () at demo.lua:8
#3  luafoo () at demo.lua:5
#4  luafoo () at demo.lua:5
#5  luabar () at demo.lua:13
#6  init () at demo.lua:21
#7  main () at demo.lua:26
#8  main chunk () at demo.lua:30
#9  ccall (...) at ldo.c:780
 ...
#13 lua_pcallk (...) at lapi.c:1142
#14 main (...) at lua.c:788
```

What differs from CPython:

| | CPython | Lua |
| --- | --- | --- |
| Frame chain | `_PyInterpreterFrame.previous` | `CallInfo.previous` |
| Frames stepped over | entry frames (`owner`) | the `CallInfo`s of C functions (`CIST_C`), such as `pcall`'s |
| What lives in the arena | whole code objects | a function's instruction array, moved there when it is finished |
| A frame's PC | `instr_ptr` + shadow + 1 | `savedpc` + shadow (it already points past the call) |
| End of the chain | the entry frame with no previous frame | a thread's `base_ci`; if another thread was running when this one was entered (a coroutine's resumer), the walk carries on at that thread's frames |
| Context to resume in C | saved by whoever enters the outermost interpreter loop | saved where a thread is entered from C: a call at the base level, and `resume` |
| Entry point | `_Py_CallNativeFromPython(thunk, env)` | `lua_callnative(L, thunk, env)` |
| Function names | `co_qualname` | the name a function was declared with, which the parser now keeps (`Proto.uname`); otherwise `function <file:line>` or `main chunk`, as in Lua's tracebacks |

Below a coroutine's functions come those of the thread that resumed it
(`body`, then `driver`, then `main chunk`, for a coroutine started in
`driver`). Functions loaded from a precompiled chunk have lines but no
declared names. `testes/all.lua` passes.

linkpy's Lua-host bindings call through `linkpy::lua::call_native`, the twin
of the Python one; `cross_lua_backtrace` checks the result
(`-DLINKPY_UNWIND_LUA_INTERP=<that lua>`):

```text
#0  divide (a=..., b=...) at linkstub.cpp:80
 ...
#4  luaW_transitionshim ()
#5  inner () at app.lua:9
#6  outer () at app.lua:14
#7  main chunk () at app.lua:18
#8  ccall (...) at ldo.c:780
```

## Three languages in one stack

The two interpreters need to know nothing of each other for their frames to
appear together. In `threelang/`, a Python program (`app.py`) calls a Lua
function (`src/mytest.lua`) through its linkpy binding, and the Lua function
calls a C function (`lua/unwtest.c`) through the Lua VM's entry point.
`threelang/setup.sh` builds the patched Lua position-independent and a linker
tree with the patched CPython as the host and that Lua linked into the stub
library; `threelang/run.sh` stops in the C function under stock gdb:

```text
#0  c_function () at unwtest.c:11
#1  luaW_transitionshim () from liblinkstub.so
#2  quotient () at mytest.lua:11
#3  divide () at mytest.lua:19
#4  ccall (...) at ldo.c:783
 ...
#8  lua_pcallk (...) at lapi.c:1142
#9  linkpy::lua::run_function<double, int, int> (...) at luacpputils.hpp:233
#10 linkpy::lua::run_function<double, int, int> (...) at luacpputils.hpp:257
#11 divide (...) at linkstub.cpp:59
#12 operator() (...) at linkstub.cpp:76
#13 operator() (...) at pycpputils.hpp:538
#14 _FUN () at pycpputils.hpp:536
#15 _PyUnwind_TransitionShim ()
#16 halve () at app.py:11
#17 main () at app.py:15
#18 <module> () at app.py:18
#19 _PyEval_EvalFrame (...) at pycore_ceval.h:124
 ...
#35 _start ()
```

Frames 2 and 3 are Lua functions and 16 to 18 Python functions; the rest is
native. Each interpreter brings its own transition frame (1 and 15) and its
own way back to C at the end of its chain: the Lua rules resume in `ccall`,
where linkpy entered the VM, and the Python rules in the function that
entered the outermost interpreter loop. Frames 9 to 14 are linkpy's: the code
that calls the Lua function, the generated C trampoline `divide`, and the
closure of the Python binding. Nothing was added for the combination.

## The patched gdb

Stock gdb is enough for everything above. Three small changes to gdb 17.1
remove its limits: the `pycallocs-python-frames` branch of
<https://github.com/difcsi/binutils-gdb>, which is the `contrib/gdb`
submodule (shallow), also kept as patches in `gdb-patches/`.
`./gdb-build.sh` checks it out and builds it. The shallow checkout fetches
one commit (75 MB) because that branch is the fork's default branch and the
submodule is pinned to its tip; pinned anywhere else, git falls back to
fetching the whole history.

| Patch | Effect |
| --- | --- |
| `'V'` CIE augmentation: frames not laid out on the stack | The inner-frame check is skipped next to such frames. CPython marks its Python frame rules `"zV"`; stock gdb skips the unknown letter. 20,000 Python frames unwind to `_start`, where stock gdb gives up between 400 and 700. |
| Remember the values of `DW_CFA_val_expression` rules | Linear instead of quadratic: 700 frames in 0.23 s (stock: 5.7 s), 20,000 in 0.9 s. |
| DWARF registers 58 and 59 are fs_base and gs_base | A transition can find the current Python frame through the thread state with nothing stashed: `call_native_tls` and `call_native_inline` work. |

## Python frames below any native code

Everything above shows Python callers only below native code that was reached
through `_Py_CallNativeFromPython`. With the fs_base patch that restriction
goes: `evalframes.py` writes a copy of the interpreter, `python-pyframes`, in
which the debugger-facing frame information of `_PyEval_EvalFrameDefault`
itself leads into the Python frames. `./pyframes.sh` does that and shows a
trace from an ordinary builtin, with no linkpy and no transition call:

```text
#0  os_getpid (...) at posixmodule.c.h:5271
#1  _PyObject_VectorcallTstate (...)
#2  PyObject_Vectorcall (...) at call.c:327
#3  _PyEval_EvalFrameDefault (...) at generated_cases.c.h:1573
#4  inner () at anywhere.py:18
#5  outer () at anywhere.py:28
#6  <module> () at anywhere.py:66
#7  _PyEval_EvalFrame (...) at pycore_ceval.h:124
#8  _PyEval_Vector (...) at ceval.c:2450
 ...
#23 _start ()
```

The same holds below an extension module (`zlib`), a ctypes call through
libffi, a `time.sleep` with the GIL released, nested interpreter loops, a
worker thread, and when stopped inside the loop itself (it is then frame 0,
with its own locals still readable). 20,000 recursive frames take 4 s.

How: a debugger prefers an entry in `.debug_frame` over the compiler's in
`.eh_frame` with the same start address. The tool copies the compiler's entry
for the loop, instruction for instruction, so the loop's CFA and locals stay
right, and puts two rules in front. The return address becomes the current
Python frame's PC, and `r12` that frame. "Current" is found through the thread
state, and that through fs_base: `_Py_tss_tstate`, or `_Py_tss_gilstate` while
the GIL is released. A thread with neither, or with no Python frame, gets the
loop's real return address, that is, unwinds natively as before. Every
constant is read from the binary.

It needed one change in CPython: the saved context used to be the outermost
loop's own, and resuming inside the loop would now lead straight back into the
Python frames. It is the loop's caller's instead.

Limits: stock gdb cannot read fs_base in a frame rule and stops at the loop's
frame, which is why this is a separate binary (the original keeps working
with it). The build must not be a shared `libpython`, whose TLS block is not
at a fixed offset from fs_base. Code created and then called without leaving
the loop is unnamed until the next entry into it.

The same for Lua: `evalframes.py` recognises the patched `lua` and does this
to `luaV_execute`, and `lua/luaframes.sh` shows the result, here from
`os.time()`:

```text
#0  os_time (L=...) at loslib.c:348
#1  precallC (...) at ldo.c:663
#2  luaD_precall (...) at ldo.c:736
#3  luaV_execute (L=..., ci=...) at lvm.c:1765
#4  inner () at anywhere.lua:9
#5  outer () at anywhere.lua:14
#6  main chunk () at anywhere.lua:19
#7  ccall (...) at ldo.c:783
 ...
#12 main (...) at lua.c:788
```

It holds through `pcall`, in a `table.sort` comparator, inside a coroutine
(before and after a yield, with the resumer's functions below), with the loop
as frame 0, and 20,000 frames deep (0.6 s). Lua has no counterpart of
CPython's thread state for a rule to start from, so the VM now keeps one:
`luaW_running`, a thread-local naming the `lua_State` whose loop is the
innermost one running, set on entry to the loop and put back by whoever may
have run another thread's. The same limits apply (patched gdb, `lua` not
built as a shared library).

## Other tools

Only a debugger that prefers `.debug_frame` gets the Python view; that is the
point of the split.

| Tool | Sees |
| --- | --- |
| glibc `backtrace()` (libgcc), in-process | the native stack |
| `eu-stack -p` (elfutils 0.194) | the native stack: `c_function`, the shim, the binding, `_PyEval_EvalFrameDefault`, ... (`PYSHIM_SLEEP=20 python demo.py call_native_cpython` parks a process for it) |
| `eu-stack` on the variant with rules in `.eh_frame` (`call_native`) | stops after the shim |
| perf | not tried: recording is refused on this machine (`perf_event_paranoid` = 4). `--call-graph dwarf` unwinds a copied stack with `.eh_frame`, so it cannot reach heap frames in any case |
| libunwind, lldb | not tried |

## What the experiments established

| Question | Result |
| --- | --- |
| Does gdb accept non-code "return addresses"? | Yes, if frame information covers them. |
| Real heap frame address as CFA | Rejected: "previous frame inner to this frame". |
| Same CFA for every Python frame | Rejected on recursion: "previous frame identical to this frame". |
| Bytecode addresses themselves as PCs | Unsafe: `up` + `finish` writes a breakpoint into live bytecode; the interpreter segfaults. Hence the shadow. |
| PC range in a data section | gdb finds a data symbol and will not look up function or line. The section must be code-flagged. |
| Transition rules in `.eh_frame` | Works in gdb, but a C++ exception crossing the frame terminates the process. |
| Truthful `.eh_frame` + Python-view `.debug_frame` | Works; gdb's `fde_is_less_than` sorts `.debug_frame` entries first, by design. |
| A rule for `rsp` that reads `rsp` | Works, but gdb's cost becomes cubic in depth: it remembers a frame's CFA and recomputes registers through every younger frame. The rule takes the CFA from the expression's initial stack instead. |
| Current frame from thread state via fs_base (DWARF reg 58) | Stock gdb: "Unable to access DWARF register number 58". |
| Current frame from a module thread-local (`DW_OP_form_tls_address`) | Works in gdb; glibc `backtrace()` aborts on it. |
| Rules attached inline to a compiled C function | Works with gcc and clang (`call_native_tlsvar`). |
| ELF image with a NOBITS `.text` and no program headers, through the JIT interface | Accepted by gdb. |

## Limits

- On stock gdb the unwind cost is quadratic in Python depth (0.7 s at 200
  frames, 2 s at 400): it re-derives `r12` through every younger frame.
- On stock gdb the synthetic CFA, which rises one byte per Python frame,
  overshoots the real stack when a single interpreter loop holds too many
  Python frames, and gdb refuses the step back to native frames: 400 frames
  work, 700 do not. The Python frames still print.
  (The patched gdb has neither limit. For Lua the stock limits are looser:
  600 frames take 4 s and still reach `main`.)
- On stock gdb, Python frames show only below native code that was reached
  through a transition. The patched gdb and `evalframes.py` lift this.
- The arena never shrinks. The slot of a dead code object is reused, but only
  by a code object of exactly the same size.
- x86-64 ELF and gcc only (clang was tried for the stand-alone shims, not for
  CPython); with the GIL; no JIT.
- Not tested: free-threaded builds, perf, `eu-stack`, lldb.

## Files

| File | Purpose |
| --- | --- |
| `cpython-code-arena.patch` | The CPython changes, six commits (also the `bytecode-keyed-unwinding` branch of `contrib/cpython`). |
| `cpython-build.sh`, `run.sh` | Build that CPython; build the test extension and show a trace. |
| `gdb-patches/`, `gdb-build.sh` | The three patches to gdb 17.1 (the fork's branch, as files) and the script that fetches and builds the fork. |
| `pyshim.c` | Test extension: the transition styles that were tried. |
| `transition.S` | The split `.eh_frame` / `.debug_frame` shim standing alone. |
| `shim.S` | Shims with the rules in `.eh_frame`. |
| `gencfi.py`, `constants.sh`, `offsets.c` | Frame rules as byte strings for those stand-alone shims, and the layout constants they need. CPython itself uses neither. |
| `demo.py`, `deep.py`, `loop.py` | Test programs. |
| `exc.cpp`, `exc_ehframe.cpp`, `exc_split.cpp` | C++ exception behaviour with each transition style (build lines below). |
| `evalframes.py`, `pyframes.sh`, `anywhere.py` | The interpreter loop as a transition: the post-link tool (for CPython and Lua), a driver, and a program that calls C in several ordinary ways. |
| `synthetic/` | The mechanism with fake frames and fake bytecode. |
| `lua-unwind.patch`, `lua/` | The Lua VM change, and its build script, test module and demos; `luaframes.sh` and `anywhere.lua` are the Lua twins of the two above. |
| `threelang/` | One backtrace with C, Lua and Python frames: a Python host calling Lua through linkpy, and Lua calling C. `setup.sh` sets up the patched Lua and a linker tree, `run.sh` shows the trace. |

## The exception tests

Run `./run.sh` once first; it generates `cfi_gen.inc` and `cfi_gen.h`.

```sh
g++ -g -O2 -o exc_split   exc_split.cpp   transition.S && ./exc_split    # caught
g++ -g -O2 -o exc_ehframe exc_ehframe.cpp shim.S       && ./exc_ehframe  # terminate
g++ -g -O2 -o exc         exc.cpp                      && ./exc          # caught, then abort
```

`exc.cpp` shows both cases for inline rules: a handler in the wrapper itself
still catches, but an exception that has to cross the transition frame aborts.

## Not done

- The interpreter loop as a transition when the interpreter is a shared
  library (`libpython`, `liblua`).
- perf, libunwind, lldb.
