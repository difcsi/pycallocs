# Bytecode-keyed unwinding: proof of concept

Stephen Kell's proposal: use CPython-side code positions as the keys of DWARF
frame information, and give the shim through which Python calls native code a
hand-crafted "transition", so that an ordinary unwinder walks Python frames
instead of the interpreter's C frames.

With the patched CPython on the `bytecode-keyed-unwinding` branch of
`contrib/cpython`, **unmodified gdb 17.1** prints this when stopped in a C
function called from Python, with no gdb scripts and no help from the program:

```text
#0  c_function () at pyshim.c:35
#1  _PyUnwind_TransitionShim ()
#2  pyfoo () at demo.py:8
#3  pyfoo () at demo.py:7
#4  pyfoo () at demo.py:7
#5  gen () at demo.py:12
#6  pybar () at demo.py:16
#7  K.__init__ () at demo.py:23
#8  main () at demo.py:27
#9  <module> () at demo.py:30
#10 _PyEval_EvalFrameDefault (...) at ceval.c:1516
#11 _PyEval_EvalFrame (...) at pycore_ceval.h:119
 ...
#22 Py_RunMain () at main.c:772
#27 _start ()
```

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
3. **The chain ends in a saved context.** The outermost interpreter loop of a
   thread saves, like a `jmp_buf`, a PC inside itself and the registers its
   own frame information is expressed in. At the end of the Python frames the
   rules hand that back, and the compiler's frame information takes over from
   the loop's own frame (frame 10 above).
4. **A transition frame diverts the unwinder.**
   `_Py_CallNativeFromPython(thunk, env)` calls through a small shim with a
   truthful `.eh_frame` and a `.debug_frame` whose return-address rule yields
   the calling Python frame's PC. gdb prefers `.debug_frame`; C++ exceptions
   and `backtrace()` use `.eh_frame` and are unaffected.
5. **Names and lines** are written by CPython itself: on the way into a
   transition it describes every code object created since the last one (a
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
#8  _PyEval_EvalFrameDefault (...) at ceval.c:1516
```

Only the Python-host tests are meaningful in such a tree: an in-tree CPython
embedded in a C host cannot find its standard library, which fails the
C-host tests for unrelated reasons.

The entry point is not specific to linkpy. Called through ctypes
(`ctypes.pythonapi._Py_CallNativeFromPython`) it gives the same kind of trace.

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

- gdb's unwind cost is quadratic in Python depth (0.7 s at 200 frames, 2 s at
  400): it re-derives `r12` through every younger frame.
- The synthetic CFA rises one byte per Python frame, so too many Python frames
  inside a single interpreter loop overshoot the real stack and gdb refuses
  the step back to native frames: 400 frames work, 700 do not. The Python
  frames still print.
- The innermost frame must be native and must have been reached through a
  transition.
- The arena never frees or reuses a code object's memory.
- x86-64 ELF and gcc only (clang was tried for the stand-alone shims, not for
  CPython); with the GIL; no JIT.
- Not tested: free-threaded builds, perf, `eu-stack`, lldb.

## Files

| File | Purpose |
| --- | --- |
| `cpython-code-arena.patch` | The CPython changes, three commits (also the `bytecode-keyed-unwinding` branch of `contrib/cpython`). |
| `cpython-build.sh`, `run.sh` | Build that CPython; build the test extension and show a trace. |
| `pyshim.c` | Test extension: the transition styles that were tried. |
| `transition.S` | The split `.eh_frame` / `.debug_frame` shim standing alone. |
| `shim.S` | Shims with the rules in `.eh_frame`. |
| `gencfi.py`, `constants.sh`, `offsets.c` | Frame rules as byte strings for those stand-alone shims, and the layout constants they need. CPython itself uses neither. |
| `demo.py`, `deep.py`, `loop.py` | Test programs. |
| `exc.cpp`, `exc_ehframe.cpp`, `exc_split.cpp` | C++ exception behaviour with each transition style (build lines below). |
| `synthetic/` | The mechanism with fake frames and fake bytecode. |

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

- Reusing arena memory. It needs the debugger told when a name stops applying.
- The gdb changes that would lift the depth limits or let a transition find
  the current frame from thread state (and so be attached to the interpreter's
  own calls into C).
- Other consumers: perf, libunwind, liballocs' stack walker. Lua hosts.
