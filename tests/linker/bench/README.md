# LinkPy benchmark drivers

The fixtures `python_bench_divide` and `python_bench_structs` (under
`tests/linker/cpython/`) print microseconds per call and run as ordinary
tests; the scripts here drive them, and NGINX Unit, the way the numbers in
`docs/LINKPY_OVERHEAD_2026-11-02.md` were taken. All default to the main
build (`linker/build`) and write their files under `<build>/bench/`.

| script | what it measures |
|---|---|
| `cg_bench.sh [-B build] [-H hdr] [label]` | instructions per call (callgrind), immune to machine load; `-H` measures a header variant |
| `wall_bench.sh [-B build] [-r N] [label[=hdr]]...` | microseconds per call, variants interleaved per round, min / median |
| `start_time.sh [-B build] [-c] [label]` | a cache-hit process start: wall time, with `-c` a callgrind profile |
| `unit_wrapper.sh <linkpy tree> <out dir>` | a `linkpy-unitd` for another LinkPy tree (a worktree of an older commit), for A/B |
| `unit_bench.sh [-r N] [name=unitd]...` | Unit end to end, p50 per request, upstream vs any wrappers |
| `stub_compile.py [-B build] [-r N] [--tests a,b] [--baseline label] [label]` | what a cache miss costs: the process start that compiles the linkstub, and that compile phase by phase (each translation unit parsed and compiled alone, the link, GCC's `-ftime-report`, whether the precompiled header was used); see below |
| `cross_bench.py [-B build] [-r N] [-n calls] [--routes ...]` | microseconds per Lua → Python call by route (hand-written bridge, cffi, lupa, PolyLink by value / by reference / from the Lua fork); see below |

Recipe that gave stable numbers on a shared laptop: pin the timed process to
one performance core (`BENCH_CPU`, default 2; `BENCH_CPUS` 0-3 for Unit),
interleave the variants inside each round, take the min and the median of at
least five rounds, and rank changes by instruction counts when the machine is
busy. To compare against an older commit, build it in a worktree
(`git worktree add ../old <commit>`, configure and build its `linker/build`,
copy the two bench fixtures in if the commit predates them) and point the
scripts at it with `-B` or `unit_wrapper.sh`.

```sh
tests/linker/bench/cg_bench.sh                      # Ir per call, this build
tests/linker/bench/wall_bench.sh -r 6 current       # us per call, six rounds
tests/linker/bench/start_time.sh -c                 # a cache-hit start, profiled
tests/linker/bench/unit_wrapper.sh ../old /tmp/old  # then:
tests/linker/bench/unit_bench.sh upstream=$HOME/Develop/unit-baseline/build/sbin/unitd \
    old=/tmp/old/linkpy-unitd current=$HOME/Develop/unit/build/linkpy-unitd
```

## Lua → Python by route (`cross_bench.py`)

What one call from Lua into Python costs, depending on what carries it, and
how much code each way of carrying it takes. Every route is a ctest that runs
the same Lua loop (`lua_py/benchloop.lua`: 1000 checked warm-up calls, then
`LINKPY_BENCH_CALLS` timed ones, in CPU time, `os.clock`) against the same
Python file (`tests/linker/cross/bench_lua_py/src/shapes.py`) on the same
CPython (the build's `PYTHON_LIB`), and prints the `bench <workload>: <µs>
us/call` line of the other fixtures.

| route | ctest | what carries the call | how the struct crosses |
|---|---|---|---|
| `hand` | `bench_lua_py_hand` | `lua_py/handbridge.c`, a Lua C module on the CPython API | copied, field by field, into a `SimpleNamespace` |
| `cffi` | `bench_lua_py_cffi` | a library cffi generates in embedding mode (`lua_py/cffi_build.py`), called from the Lua C module `lua_py/cffishim.c` | copied into a C `struct Point`, which Python sees as a cffi object |
| `lupa` | `bench_lua_py_lupa` | lupa, with Python as the host process and Lua as the guest | not copied: Python gets lupa's wrapper of the Lua table |
| `polylink-value` | `cross_bench_lua_py` | the linkstub, with the generated Lua host wrapper | copied through `struct Point` into a `SimpleNamespace` |
| `polylink-ref` | `cross_bench_lua_py_ref` | the same, with `LINKPY_CROSS_BYREF=1` | not copied: a luaproxy userdata gives its address, Python gets a pycallocs proxy of the same object |
| `polylua-native` | `cross_bench_lua_py_native` | the same, run by the `contrib/lua` fork | not copied: the argument is the fork's native foreign value |

Two workloads. `describe(p)` returns `p.x + p.y` of a `struct Point` holding
(3, 4) and is the one a by-route comparison is about, since the routes differ
in how the aggregate crosses. `divide(6, 3)`, two ints in and a float out, is
the fixed cost of a call; the two by-reference routes do not run it.

### How it measures

The script reads each test's command and environment from
`ctest --show-only=json-v1` and runs it itself, pinned to one CPU. It chooses
the CPU on the machine it runs on: one of the cores with the highest maximum
frequency (the performance cores of a hybrid processor), and not CPU 0's core
when there is another; `BENCH_CPU` overrides. Then:

1. every route once with 1000 calls: the linkstub is compiled and cached, and
   a route that cannot run is found before anything is timed;
2. every route once at full length, result thrown away, so that no route is
   timed in the state the priming left the core in (a route that aborts under
   liballocs leaves it idle for ten seconds, and the next one then runs
   faster than it ever does again);
3. the rounds (`-r`, default 7), each starting one route further down the
   list;
4. more rounds, up to `--max-rounds` (default three times `-r`), for as long
   as the `describe` times of some route vary between rounds by more than
   `--precision` (default 5 percent). The variation is the interquartile
   range over the median, `spread_pct` in the table, so one slow round among
   many does not count. Rows still above the precision at the end are named
   in a warning, and the generated figure's header says so: take those
   numbers again on a quieter machine.

Per route and workload it reports the min, the median and the spread over the
rounds, and `rel_to_hand`: the median over the rounds of the route's time divided by the
`hand` route's time *in the same round*. The two were taken moments apart, so
drift of the machine during the run cancels in the ratio; dividing one
route's best round by another's does not have that property.

The loop times itself (`benchloop.lua` reads the clock around the timed calls
only, after 1000 untimed ones), so a per-call time holds nothing the process
does before or after the loop, on any route. That part is reported on its
own, as `startup_ms`: the median over the rounds of the wall-clock time of the
whole process, less its calls at the per-call time it printed. It covers
starting the interpreters, the auditor loading the cached linkstub, and, on
the two by-reference routes, the liballocs runtime, which maps its metadata
and indexes the process's memory when it starts. The time a by-reference
route takes per call beyond the by-value one is therefore not start-up: it is
there on every call. How often the liballocs runtime is asked about an object
per call is counted too, from the summary it prints at exit (the growth of
its count from the 1000-call run to a full one, over the calls between them):
the script prints it and keeps it as `queries_per_call` in the json. It was
4.0 on both by-reference routes when this was written.

Lines of code (`route_loc`) are counted with
`cloc --by-file --docstring-as-code` over the files that exist for one route
only, `Route.sources` in the script: its glue and its caller, that is
everything it needs besides the callee and the timing loop, which all routes
share. Build-system lines are counted for no route (each needs some: a C
module to compile, a generator to run, stubs to generate), nor is `pyrun.c`,
which exists only to make the comparison fair. Strings that hold code, the
interface text cffi is given and the Lua chunk lupa runs, count as code. The
two by-reference routes have the same files, hence the same count; theirs
includes `clib/points.c`, the helper a host needs today to obtain a typed
object. `figure10.json` has the count of every file, for a different rule.

### What to keep in mind when reading the numbers

* The baselines run as they would be used, without the auditor and without
  the liballocs preload. The by-reference routes need both.
* `hand` is the best case of a hand-written bridge: it looks the two
  callables up once and holds the GIL from load to exit. PolyLink resolves the
  callable on every call, so that a reload is seen, and parks the GIL between
  calls (`docs/LINKPY_OVERHEAD_2026-11-02.md`, section 2, prices both).
* By value against by reference is not "a copy against no copy" alone. On
  every call the by-reference host wrapper looks `luaproxy` up in
  `package.loaded` (two table lookups, no `require`) and calls its
  `address_of` through one `lua_pcall`; on the contrib/lua fork a native
  foreign value gives its address directly, when the wrapper is built with
  `-DLUA_USE_LIBALLOCS` (`linker/lua/luacpputils.cpp`), the
  Python side calls `allocs.proxy_from_address`
  (`linker/cpython/pycpputils.cpp`), and the whole process, CPython's
  allocator included, runs under the liballocs preload, which the by-value
  route does not. A control for the last point (the by-value route and `hand`
  under the same preload) is not part of the script.
* `polylua-native` still goes through the generated host wrapper; only the
  argument is native. Calling the linkstub's symbol straight from
  `allocs.load`, with no wrapper, needs liballocs metadata for the
  JIT-compiled linkstub and is not implemented
  (`docs/CROSS_LANGUAGE_OPEN_QUESTIONS.md`, question 5).
* lupa brings its own Lua; `figure10.json` records which (`info lua=`), and
  the lupa version. Its test is run by `lua_py/pyrun.c`, a launcher linked
  against `PYTHON_LIB`, not by the `python3` binary lupa is installed for: a
  distribution's `python3` may be linked statically, and then runs this
  callee about 1.6 times faster than the shared library the other routes
  embed. The launcher prints `info python=shared` and the script requires it.
* The by-reference app first has Python write to the object and reads the
  write back in Lua, and both by-reference routes print which kind of value
  they handed over (`info view=proxy` / `view=native`); the script fails a
  route whose view does not match its name.

A route the build does not have is reported as `missing`, one that does not
produce a checked `describe` time as `failed`, each with the reason, and the
others are still measured. Routes go missing when their prerequisite is absent
at configure time: `-DLINKPY_BYREF_TESTS=ON` for the two by-reference routes,
a `contrib/lua` built with `LIBALLOCS_CONFIG=1` (`-DLINKPY_POLYLUA_INTERP`)
for `polylua-native`, cffi for `cffi`, and for `lupa` an interpreter that can
import it (`-DLINKPY_BENCH_LUPA_PYTHON`, default the venv below). Re-run
`cmake` after installing one.

### Reproducing the report's figure

Needs, besides the LinkPy build: `cloc`, `taskset`, cffi for the build's
`python3`, and lupa (2.8 was used) in a venv of the same `python3`. Nothing
in the script names a machine: paths come from the build, the CPU from the
topology, and the stopping rule from the spread it observes.

```sh
python3 -m venv linker/build/bench/venv && linker/build/bench/venv/bin/pip install lupa
cmake linker/build && cmake --build linker/build -j
python3 tests/linker/bench/test_cross_bench.py    # the script's own tests
tests/linker/bench/cross_bench.py                 # 7 rounds of 200000 calls
cp linker/build/bench/fig10/figure10.tex <report>/link/figures/call_overhead.tex
```

`tests/linker/bench/cross_bench.py -r 2 -n 20000 --allow-missing` is a quick
look. Output, under `<build>/bench/fig10/`:

* `figure10.csv`, columns
  `route,label,workload,status,min_us,median_us,spread_pct,rel_to_hand,rounds,calls,route_loc,startup_ms,note`
  (`label` is the bar's name in the report);
* `figure10.json`: every sample (per-call times, `startup` and
  `queries_per_call` of each round), the `info` lines, each route's command and
  environment, the per-file line counts, the commits of this repository and
  of the Lua fork, the build's settings, the machine and its load;
* `figure10.tex`: the figure itself, a `tikzpicture` the report `\input`s.
  Per route it draws the median of the `describe` samples (left axis) and
  `route_loc` (right axis), each scaled to its own tallest bar, a dashed line
  at the `hand` route's cost, and a dashed outline with a question mark for a
  route that was not measured. Nothing in it is typed by hand.

## The linkstub JIT compile (`stub_compile.py`)

What the first process to load an init library pays to compile its linkstub,
and where that time goes. Per test (default: `python_struct`,
`python_bench_structs`, `lua_struct`, `cross_lua_calls_py_point`, one per
flavour of stub), the script runs the test with an empty cache of its own
(`cold_s`) and with that cache filled (`warm_s`), then replays the test's
`LINKSTUB_BUILD_CMD` on the `linkstub.cpp` the auditor generated: the whole
command (`compile_s`), each translation unit it compiles parsed only
(`-fsyntax-only`) and compiled to an object, the link alone, GCC's
`-ftime-report` for the generated unit (`report_parsing`, `report_templates`,
`report_opt_generate`), and whether the precompiled header the command
`-include`s was loaded (`pch`: `used`, `rejected: <GCC's reason>`, `none`).
Runs are pinned as in `cross_bench.py`; times are the min over `-r` rounds
(default 3; take 7 when the machine is busy), wall clock.

Each run is kept as `<build>/bench/stub_compile/<label>.json`. `--baseline`
adds the ratio of `cold_s` and `compile_s` to an earlier run, which is how the
prebuilt marshaller and precompiled header (`linker/linkstub.cmake`) were
measured, the `before` run taken on the build that still compiled the
marshaller sources:

```sh
tests/linker/bench/stub_compile.py before              # the old build
cmake --build linker/build                             # the change
tests/linker/bench/stub_compile.py -r 7 --baseline before after
python3 tests/linker/bench/test_stub_compile.py        # the script's own tests
```

| test | cold start before | after | compile before | after |
|---|---|---|---|---|
| `python_struct` | 2.15 s | 0.57 s | 2.06 s | 0.56 s |
| `python_bench_structs` | 3.09 s | 1.22 s | 2.87 s | 1.22 s |
| `lua_struct` | 1.00 s | 0.24 s | 1.09 s | 0.24 s |
| `cross_lua_calls_py_point` | 2.77 s | 0.70 s | 2.79 s | 0.69 s |

(g++-16, an Intel hybrid laptop pinned to a P-core, 2026-11-30.) What is left
is the generated code itself: instantiating the reflection-based marshalling
templates for the stub's structs and optimising the result at `-O2`, which is
why the stub with the most struct shapes (`python_bench_structs`) gained least.

## Proxy life cycle (`proxy/proxy_bench.py`)

What it costs the by-reference crossing to give a C object a proxy: the
liballocs queries a proxy's creation makes, the base proxy's registration and
death, and what a Lua -> Python call that hands such an object over adds.
`proxy_bench.py` runs a fixed set of probes and keeps the result as
`<build>/bench/proxy/<label>.json`, so a change can be measured against an
earlier state with the same command:

```sh
cmake --build build --target bench_proxy_tools        # pcount*.so, ptrprobe.so, qcost.so, bintree.so
cmake --build build --target test-libs                # the Alaska bintree of the walk_alaska items
tests/linker/bench/proxy/proxy_bench.py -B build -r 5 --label before
# ... change ...
tests/linker/bench/proxy/proxy_bench.py -B build -r 5 --label after
tests/linker/bench/proxy/proxy_bench.py -B build --compare before after
#   pfa_fresh: 3188 -> 1811 cycles (-43.2 %), queries 5.00 -> 3.00   (91e86b4 vs 033bf1f)
```

**What the numbers are.** User-mode cycles (and instructions) counted
in-process with `perf_event_open` (`pcount.c`) around the timed loop only, as
the difference of a long and a short loop so that the counting overhead
cancels: start-up, the linkstub's JIT compile, the kernel's share and the
clock swings of a shared machine are not in them. `queries` is the delta of
liballocs' `__liballocs_hit_heap_case` counter per iteration, that is, how many
heap-case `get_info` queries one iteration made. Runs are pinned to one CPU
(chosen as in `cross_bench.py`; `BENCH_CPU` or `--cpu` override), `-r` is the
number of repetitions (inside the tool for the micro-benchmarks and route
loops, whole processes for the walks), `cycles` the median and `cycles_min` the
minimum. Paths, environments and working directories come from the build's
ctest listing (as in `cross_bench.py`) and `CMakeCache.txt`; the allocs
extension is put on `PYTHONPATH` (the by-reference ctest environments set
none). `--preload SO` replaces the `liballocs_preload.so` entry of every
`LD_PRELOAD` used, for a liballocs other than the one the build points at;
`--route-build DIR` takes the route items' environments from another build.
`--only REGEX` measures a subset (the label's file then holds just those).

| item | what it measures |
|---|---|
| `pfa_fresh`, `pfa_hit` | `allocs.proxy_from_address(addr)` on a C-owned point (`micro_py.py`, the bundled Python): with no other proxy alive, so each call creates one and the previous one dies; and with another proxy alive, so the call finds it |
| `pfa_cycle1000`, `pfa_hit1000` | the same over 1000 distinct points round-robin, each proxy dead (`cycle`) or alive (`hit`) when its address comes round again: colder caches |
| `describe_proxy`, `describe_ns` | the callee `describe(p)` on a live proxy and on a namespace of two ints: the cost of reading fields of a proxy |
| `route_value`, `route_ref`, `route_native` | `app_counted.lua`: the describe loop of the `cross_bench_lua_py*` routes (a struct by value; a `points.so` object by reference through luaproxy; the same through the contrib/lua fork's native value) |
| `c_full`, `c_noop` | `micro_lua.lua` + `ptrprobe.c`: `linkpy::lua::ptr_from_proxy`, the host wrapper's per-call sequence (the `package.loaded` lookup of `luaproxy`, `address_of`), against a C function that does nothing |
| `walk_raw_fresh`, `walk_raw_kept` | `walk_py.py`: a depth-first walk of a 1023-node binary search tree owned by C (`bintree.so`, plain allocscc), per node visit. `fresh`: each node's proxy dies after its visit, so every pass re-proxies every node; `kept`: a proxy of every node is held, so pointer reads find a live base proxy |
| `walk_alaska_fresh`, `walk_alaska_kept` | `walk_elflib.py`: the same walk on the `tests/py` Alaska-transformed bintree, loaded the way the suite loads it (elflib), in that suite's environment, with its cwd a `tests/py` test directory because elflib searches `./` first |
| `q_*` | `qcost.py`: one liballocs query (`__liballocs_get_alloc_info`, with and without the size), an attach+detach of a lifetime policy, a `getenv` and an empty loop, from C |

The `bench_proxy_tools` target and every item that uses the
`cross_bench_lua_py_ref` spec (the `route_*` and `c_*` items and the
by-reference probes) need `LINKPY_BYREF_TESTS=ON` and a Lua; the walks also
need `test-libs` (the Alaska bintree). An item whose ctest or tool is missing
is reported as not measured and the others still run.

**Tracing and attribution** (not run by `proxy_bench.py`; they stop the
process, so they give counts and shares, not cycles to compare):

* `proxytrace.py` is a gdb script that follows base proxies in a pycallocs
  process: requests (`Proxy_GetOrCreateBase`: hit, create, fail), creations
  (first, re-proxy of an object whose proxy died, new object at an old
  address), deaths, and every liballocs query by the first `vmextensions/`
  frame above it. It prints one `PROXYTRACE {json}` line (and writes `PT_OUT`
  when set; `PT_START=<function>` opens the window late). Run it through
  `gdbwrap.sh`, which gives `LD_PRELOAD`/`LD_AUDIT`/`LD_LIBRARY_PATH`/
  `GLIBC_TUNABLES` to the inferior only (they crash gdb itself):
  `gdbwrap.sh proxytrace.py $PYTHON walk_py.py build/bench/proxy/bintree.so 127 3 fresh`
  in the environment of `cross_bench_lua_py_ref` (minus `LD_AUDIT`, plus
  `PYTHONPATH`, `PROXY_BENCH_LIB=build/bench/proxy` and `META_BASE=build/bench/proxy/meta`).
  Differences of runs with 1 and 3 passes, divided by the visits, give the
  per-visit events.
* `sitecost.py [--inline] DATA CYCLES_PER_ITER` splits a `perf record -g` call-graph
  profile into the cycles spent below each liballocs query site
  (`__liballocs_get_alloc_info <- addrproxy_initlength`, ...). Record through
  `perfwrap.sh record -F 20000 -g -- <command>` (same loader-variable rule as
  `gdbwrap.sh`; `PERF` names the perf binary when `perf` is only Ubuntu's
  wrapper) and pass the cycles per iteration `proxy_bench.py` reported.
  Inlined frames are not resolved by default (`perf script --no-inline`);
  `--inline` turns that on, at 30+ minutes for a ~58k-sample profile.

The numbers move with the machine's liballocs and Python, so compare labels
taken on the same build and CPU, and re-take the `before` label after
rebuilding anything the probes load.
