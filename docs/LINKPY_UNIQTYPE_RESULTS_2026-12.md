# LinkPy uniqtype mode: results (2026-12-09)

What the uniqtype mode (`-DLINKPY_UNIQTYPE=ON`, `linker/README.md`, "Uniqtype mode
(no compiler)") costs against the JIT path, per route, and how much of the linker
test suite it covers. Measured on dev at 41b1c98, with the liballocs pin 4681752, on
er-colo-inf01 (AMD EPYC 7313P, 16 cores and 32 threads, Ubuntu 22.04, glibc 2.35), in
build `build-uq` (Python 3.15 bundled and static, stock Lua 5.5, `-DLINKPY_BYREF_TESTS=ON`).
Reproduce with:

```sh
python3 tests/linker/uniqtype/measure.py --build build-uq --runs 5
```

The environment needs `META_BASE` and `PYTHONPATH` as the by-reference tests get them.

## Method

- **Both modes under the same preload.** The uniqtype twins need the liballocs preload
  (`liballocs_preload.so` plus the base-types provider, `LD_LIBRARY_PATH`, and the
  static-TLS tunable). `measure.py` gives the JIT side exactly the same environment, so
  the preload's cost is in both columns.
- **Instructions per call.** The figure is `instructions:u` of the whole process, from
  `perf stat` (the 5.15 deb at `~/opt/perf-deb`), with `LD_PRELOAD` passed to the inferior
  only. Each run is made at N and at 2N calls, and the per-call figure is
  (count at 2N − count at N) / N, with N = 100 000. Start-up and everything outside the
  loop cancel out. A run at one call first warms the linkstub or check cache, so no JIT
  compile is counted. Each figure is the median of 5 runs, shown as [min–max].
- **Shapes.**
  - *divide*: two ints in, a float out. This is the fixed cost of a call.
  - *structs round*: the C mains of `bench_structs`, which run five calls per round
    (`take` 64 KiB, `take` 100 B, `give` 64 KiB, `give` 0, `ask(meta)`). Those are by-value
    structs carrying `char` arrays and strings. The figure is per round.
  - *describe(Point)*: a `struct Point` by value in, an int out.

  The VM-hosted routes run a small driver written by `measure.py`, with one shape per
  run, against the cross fixtures' libraries. The "loop alone" figure is the same loop
  calling a same-VM function, and can be subtracted from both columns.
- **Start-up.** The same programs at one call. Cold means an empty `LINKPY_CACHE_DIR`:
  the JIT path compiles its linkstub (in a child process, which perf counts), and the
  uniqtype mode redoes its link-time check. Warm means the cache the cold run left. Each
  figure is the median of 5 runs.
- **Load average.**
  - The per-call counts were taken at a load average of 3.85 (start) to 1.08 (end).
    Instruction counts do not depend on load; wall times would, so none was taken then.
  - Start-up was measured separately once the load had fallen: 0.71 at the start and
    1.07 at the end, both at or under 2. It is given in instructions and in wall-clock
    milliseconds.

## Per call (instructions:u)

| route | shape | JIT | uniqtype | uniqtype / JIT |
|---|---|---|---|---|
| C → Python | divide | 3205 [3121–3222] | 2582 [2471–2663] | 0.81 |
| C → Python | structs round | 64088 [63114–65401] | 64305 [64201–65020] | 1.00 |
| C → Lua | divide | 1231 [1220–1244] | 2018 [1973–2054] | 1.64 |
| C → Lua | structs round | no JIT twin | 212977 [212055–214817] | – |
| Python host → Lua | divide | 2906 [2849–2926] | 4075 [3941–4183] | 1.40 |
| Python host → Lua | describe(Point) | 34337 [34045–34737] | 28432 [28349–28701] | 0.83 |
| Lua host → Python | divide | 3598 [3493–3616] | 4831 [4787–4852] | 1.34 |
| Lua host → Python | describe(Point) | 6485 [6454–6630] | 8043 [8026–8215] | 1.24 |

The host loop alone costs 1380 (divide) and 1497 (describe) in Python, and 314 and 407
in Lua. Without it, the cross-language calls compare as follows:

| route | shape | JIT | uniqtype | uniqtype / JIT |
|---|---|---|---|---|
| Python host → Lua | divide | 1526 | 2695 | 1.77 |
| Python host → Lua | describe(Point) | 32840 | 26935 | 0.82 |
| Lua host → Python | divide | 3284 | 4517 | 1.38 |
| Lua host → Python | describe(Point) | 6078 | 7636 | 1.26 |

C → Lua `bench_structs` has no JIT twin, because the JIT path's Lua marshallers have no
array or `const char *` members. Its figure is the uniqtype mode's alone.

Earlier figures, for comparison:
- C → Python divide was ~2459 at Task 5 (N = 200 000; the spread here is 2471–2663).
- With the per-call callable cache off, it was ~3548.
- The spike measured 2267.
- C → Lua divide was ~2020 against ~1230 (Task 8), which matches this run.

The gap to the spike is ~200 instructions of `__tls_get_addr` (CPython's thread state and
the core's host token, general-dynamic TLS in a shared runtime). The ruling was to report
that gap, not to fix it with initial-exec TLS.

## Start-up

| route (program) | mode | cold, M instr | warm, M instr | cold ms | warm ms |
|---|---|---|---|---|---|
| C → Python (`bench_divide`) | JIT | 10333 | 5840 | 3700 | 1813 |
| | uniqtype | 6083 | 6028 | 1850 | 1866 |
| C → Lua (`bench_divide`) | JIT | 5020 | 3362 | 1834 | 1102 |
| | uniqtype | 3584 | 3579 | 1137 | 1143 |
| Python host → Lua (`py_calls_lua_divide`) | JIT | 8170 | 4640 | 3127 | 1477 |
| | uniqtype | 4608 | 4606 | 1429 | 1438 |
| Lua host → Python (`bench_lua_py`) | JIT | 8108 | 2237 | 3344 | 777 |
| | uniqtype | 2264 | 2203 | 813 | 748 |

The uniqtype mode's cold and warm starts are the same, as there is nothing to compile.
How much of a warm start is the liballocs preload's was not measured.

## Against the spec's Success criteria

1. **Every eligible fixture has a passing `*_uniqtype` twin: 44 of 45.**
   - In build-uq, 40 fixtures have a twin named `<test>_uniqtype`.
   - Four more have a twin under another name, because the refusal they check differs:
     `python_missing_function` and `python_missing_function_dlopen` are covered by
     `python_uq_missing_function` and `python_uq_missing_function_dlopen`, and the two
     Lua ones likewise.
   - All 44 pass; the suite passes 179 of 179.
   - The miss is `cross_bench_lua_py_native`. It runs under the `contrib/lua` fork, and
     the Lua host module is compiled against stock Lua's headers. It is not registered in
     this build either (there is no fork interpreter here).
   - The tests that are not eligible are listed under "Excluded" below.
2. **Start-up.**
   - Cold start is well below the JIT path's on every route: 1.6× to 4.1× faster in wall
     time, and 1.4× to 3.6× fewer instructions.
   - **Warm start is no slower on the two VM-hosted routes** (Python host → Lua −2.6% in
     wall time, Lua host → Python −3.7%).
   - **Warm start misses narrowly on the two C-hosted routes:**
     - C → Python: +2.9% in wall time, +3.2% in instructions.
     - C → Lua: +3.7% in wall time, +6.5% in instructions.
     - A likely cause, not investigated: liballocs loads the stub library's own `-meta.so`
       (the JIT path's linkstub has none), and the mode builds its libffi closures at load.
3. **Per call within ~15% of the JIT path, or better.**
   - **Met:**
     - C → Python divide (0.81);
     - C → Python structs (1.00);
     - Python host → Lua describe (0.83). This rests on a JIT figure that looks
       anomalous and was not investigated: ~34k instructions per call, against ~6.5k
       for Lua host → Python describe.
   - **Missed:**
     - C → Lua divide (1.64): this was expected. The JIT call is ~1230 instructions, so
       libffi's fixed 260–395 is a large share of it.
     - Python host → Lua divide (1.40; 1.77 without the loop).
     - Lua host → Python divide (1.34) and describe (1.24).
   - The cross-language routes pay for a closure and a generic conversion on both sides
     of the C pivot, where the JIT path inlines both into one trampoline. The spec keeps
     approach A whatever these numbers are.
4. This note.

## Excluded: tests of the JIT path or the auditor themselves

None of these has a twin, as there is nothing for the uniqtype mode to do in them. Most
are custom `add_test` harnesses around the auditor, which ruling R2 left un-twinned.

- **Linkstub cache:** `python_linkstub_cache`, `_untrusted`, `_nohome`, `_key`, `_bigfile`
  and `_concurrent`. There is no linkstub in this mode.
- **Check cache:**
  - The tests: `python_check_cache`, `lua_check_cache`, `python_missing_function_warm`,
    `python_missing_function_cwd` and `lua_missing_function_warm`.
  - Each is a harness around the auditor's run of the check.
  - The mode runs the same check with the same cache. Its refusal is covered by
    `*_uq_missing_function(_dlopen)`, and its cache key's working directory by
    `python_uq_audit_cache_cwd`.
- **Environment snapshot:** `python_environ_moved`, `lua_environ_moved` and
  `python_environ_huge` check the auditor's start-up snapshot of the environment. With no
  auditor, the mode takes no snapshot.
- **Heap hints:** `python_heap_hints_headers` and `python_heap_hints_dwarf` (the JIT
  path's allocator hints).
- **linkpygen and prelink:**
  - all `*_prelinked` variants (python `simple_divide`, `dlopen_divide`, `struct_arg`,
    `bytes_array` and `init_lib_dir`; lua `simple_divide`, `struct_arg` and
    `init_lib_dir`; cross `py_calls_lua_point`, `lua_calls_py_point` and
    `py_calls_lua_reject_ptr`);
  - the nine `linkpygen_*` tests;
  - `python_prelink_missing_function` and `lua_prelink_missing_function`;
  - `python_prelink_same_source` and `lua_prelink_same_source`;
  - `python_prelink_moved` and `python_simple_divide_prelinked_audited`.
- **call_native and backtraces:**
  - `python_call_native_with_transition` and `python_call_native_direct`, and the Lua
    pair;
  - `cross_py_backtrace`, and `cross_lua_backtrace` with its fixture
    `cross_lua_backtrace_run`. These need gdb and a Lua with `lua_callnative`, and are
    not registered in this build.
- **marshaller_refs:** `python_marshaller_refs` (the JIT path's marshallers' reference
  counts).
- **typecheck:** `python_typecheck_good`, `_lmap`, `_bad` and `_runner`, and the Lua four.
  These check the Python and Lua sources against the C types; they are not a route.
- **Other JIT-only tests:**
  - `python_linkstub_pch`, `lua_linkstub_pch` and `cross_linkstub_pch` (the JIT compile's
    precompiled header);
  - `python_no_build_id` (the auditor's linkstub key).
- **Not linker fixtures:**
  - `cross_reproxy_queries` (the proxy bench's liballocs query count);
  - `bench_lua_py_hand` (the hand-written Lua→Python bridge, which uses no LinkPy library).

`lua_bench_structs_uniqtype` is new with the mode and has no JIT counterpart (see
above). The plain `lua_bench_divide`, `cross_py_calls_lua_raise` and
`cross_lua_calls_py_raise` were added with it, and also run with the mode off.

## Mode off

A build configured with `-DLINKPY_UNIQTYPE=OFF` registers 105 tests. None matches
`uniqtype|uq_`, and there is no `linkpy_uq*` target. Against the test list from before
the work, the only additions are the three plain fixtures above.
