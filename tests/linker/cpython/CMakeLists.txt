# Python test suite. Mirrors ../lua/ — the value tests and typecheck tests are
# registered through the same helpers (add_linkpy_test / add_linkpy_typecheck_tests
# defined in ../tests.cmake) with LANG python. Python additionally carries the
# by-reference and heap-hints tests, which have no Lua analogue (see ../tests.cmake).

add_linkpy_test(simple_divide LANG python PRELINK UNIQTYPE)
# dlopen_divide mirrors simple_divide but resolves divide() at RUNTIME via
# dlopen("./libinit.so") + dlsym instead of linking libinit.so at load time. The
# auditor's la_objsearch redirects the dlopen to liblinkstub.so (matched by
# basename), so the dlsym'd trampoline marshals into Python -- covering the
# runtime-loading path the same auditor already drives for load-time deps.
add_linkpy_test(dlopen_divide LANG python DLOPEN PRELINK UNIQTYPE)
add_linkpy_test(struct LANG python UNIQTYPE)
# struct_arg passes a struct *argument* from C into Python (exercises
# T_to_PyObject + the reflexive argument marshalling), the mirror of struct.
add_linkpy_test(struct_arg LANG python PRELINK UNIQTYPE)
# generated_header ships no hand-written .py.h: pyhgen.py derives it from the
# python type hints (incl. a struct), exercising header generation end to end.
add_linkpy_test(generated_header LANG python GENERATE_HEADERS UNIQTYPE)
# str_arg passes a heap string by name and through a function pointer. With Alaska,
# the same main compiled by it, whose string is a handle.
add_linkpy_test(str_arg LANG python GENERATE_HEADERS UNIQTYPE)
if(USE_ALASKA)
    set(_dir "${CMAKE_CURRENT_BINARY_DIR}/str_arg")
    set(_main "${_dir}/main_alaska")
    add_custom_command(
        OUTPUT "${_main}"
        COMMAND ${CMAKE_COMMAND} -E env
                "PATH=${ALASKA_OPT_DIR}/llvm/bin:${ALASKA_OPT_DIR}/gllvm/bin:$ENV{PATH}"
                "${ALASKA_OPT_DIR}/${ALASKA_OPT_TREE}/bin/alaska" -O2 "-I${_dir}/include"
                "${CMAKE_CURRENT_SOURCE_DIR}/str_arg/src/main.c" $<TARGET_FILE:python_str_arg_init>
                "-Wl,-rpath,${_dir}" -o "${_main}"
        DEPENDS str_arg/src/main.c python_str_arg_init python_str_arg_headers ${_RUNTIME_DEP_TARGETS}
        COMMENT "linkpy python test str_arg: building main with alaska"
        VERBATIM)
    add_custom_target(python_str_arg_alaska_main ALL DEPENDS "${_main}")
    get_test_property(python_str_arg ENVIRONMENT _env)
    add_test(NAME python_str_arg_alaska COMMAND "${_main}")
    set_tests_properties(python_str_arg_alaska PROPERTIES WORKING_DIRECTORY "${_dir}" ENVIRONMENT "${_env}")
endif()

add_linkpy_typecheck_tests(LANG python)

# ---------------------------------------------------------------------------
# Heap-hints tests (Python only): linkpy emits the Yukon heap-promotion hint list
# -- the functions whose pointer arguments escape into Python. Build-time checks
# (they run the generators directly, not main under LD_AUDIT). The shared hh
# fixture covers every case of the escape rule; both the header-derived
# (pystubgen) and DWARF-derived (heaphints) paths must agree: argv_dump, mirror, sum.
# ---------------------------------------------------------------------------
add_test(NAME python_heap_hints_headers COMMAND ${CMAKE_COMMAND}
    -DPYSTUBGEN=$<TARGET_FILE:pystubgen>
    -DINCLUDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/heap_hints/include/
    -DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/heap_hints/headers
    "-DEXPECTED=argv_dump;mirror;sum"
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_heap_hints.cmake)

# DWARF path: compile the fixture (with -g, named *.py.c so the stub decl-file
# filter accepts it) into a shared lib and run the standalone heaphints on it.
add_library(heap_hints_fixture SHARED heap_hints/dwarf/hh.py.c)
set_target_properties(heap_hints_fixture PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/heap_hints/dwarf")
# -O0 whatever the build type: at -O2 the DWARF no longer carries the escaping
# pointer parameters this fixture exists to show.
target_compile_options(heap_hints_fixture PRIVATE -g -O0)

add_test(NAME python_heap_hints_dwarf COMMAND ${CMAKE_COMMAND}
    -DHEAPHINTS=$<TARGET_FILE:heaphints>
    -DBINARY=$<TARGET_FILE:heap_hints_fixture>
    -DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/heap_hints/dwarf
    "-DEXPECTED=argv_dump;mirror;sum"
    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_heap_hints.cmake)

# ---------------------------------------------------------------------------
# By-reference (ptr_arg) test: bump(struct Point *) -- Python adds 100 to p.x
# through the proxy; main asserts the write is visible back in C. Needs liballocs,
# so OFF by default (-DLINKPY_BYREF_TESTS=ON with the liballocs paths to enable).
# Its uniqtype twin hands the pointer over through conv_py's Pointer case.
# ---------------------------------------------------------------------------
if(LINKPY_BYREF_TESTS)
    add_linkpy_byref_test(ptr_arg UNIQTYPE)
else()
    message(STATUS "linkpy: by-reference (ptr_arg) test disabled; "
                   "-DLINKPY_BYREF_TESTS=ON (with liballocs paths) to enable")
endif()

# bytes_array: fixed-size char/unsigned char arrays inside by-value structs
# cross as Python bytes in both directions (embedded NULs survive; the
# Python -> C copy is zero-filled so C sees a NUL-terminated char[N]).
add_linkpy_test(bytes_array LANG python PRELINK UNIQTYPE)
# str_field: char* / const char* FIELDS of a by-value struct arrive in Python
# as str (NULL -> None), the same mapping top-level char* arguments get.
add_linkpy_test(str_field LANG python UNIQTYPE)

# Benchmarks, run as ordinary tests (they pass on exit code and print their
# numbers; see them with `ctest -R python_bench -V`, LINKPY_BENCH_CALLS sets the
# iteration count). bench_divide is the fixed cost of one trampoline call;
# bench_structs the by-value structs carrying fixed-capacity arrays in both
# directions plus a flat struct of strings as an argument.
add_linkpy_test(bench_divide LANG python UNIQTYPE)
add_linkpy_test(bench_structs LANG python UNIQTYPE)

# padded: a by-value result with padding between its members arrives with its
# padding zero -- the C caller compares, hashes or writes the struct whole.
add_linkpy_test(padded LANG python UNIQTYPE)

# marshaller_refs: the marshaller driven directly by a C++ host that catches
# its exceptions and keeps calling; a failed call (the function raises, an
# argument cannot be converted) must not leak the module's or the function's
# references. Links the marshaller and the VM template straight in, no auditor.
add_executable(python_marshaller_refs marshaller_refs/main.cpp
    "${LINKPY_ROOT}/cpython/pycpputils.cpp" "${LINKPY_ROOT}/cpython/template.cpp")
target_include_directories(python_marshaller_refs PRIVATE
    "${LINKPY_ROOT}/common" "${LINKPY_ROOT}/cpython" "${PYCALLOCS_COMMON_DIR}" ${PY_INCLUDES})
target_link_libraries(python_marshaller_refs PRIVATE ${PYTHON_LIB} ${PY_SYSLIBS})
add_test(NAME python_marshaller_refs COMMAND python_marshaller_refs
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/marshaller_refs")

# call_native: the call a Python-host binding makes into native code goes
# through the hosting Python's native-call transition when it exports one
# (_Py_CallNativeFromPython), and is direct otherwise; result and exceptions
# reach the caller the same either way. The program stands in for the host:
# one build exports a counting transition, the other none. Header only, so no
# libpython -- which, built with the transition, would define the symbol too.
foreach(_variant with_transition direct)
    set(_t python_call_native_${_variant})
    add_executable(${_t} call_native/main.cpp)
    target_include_directories(${_t} PRIVATE "${PYCALLOCS_COMMON_DIR}" ${PY_INCLUDES})
    target_link_libraries(${_t} PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(${_t} PROPERTIES ENABLE_EXPORTS ON)   # dlsym finds the stand-in
    add_test(NAME ${_t} COMMAND ${_t})
endforeach()
target_compile_definitions(python_call_native_direct PRIVATE NO_TRANSITION)

# rebind: each call sees the module as it is at that moment -- a function
# rebound in the module's namespace (what importlib.reload does) and a module
# object replaced in sys.modules -- so the callable may not be kept across calls.
add_linkpy_test(rebind LANG python UNIQTYPE)

# The auditor and the linkstub stay quiet unless debugging is requested: a
# long-running host (a web server) cannot afford a line printed per call.
set_tests_properties(python_simple_divide PROPERTIES
    FAIL_REGULAR_EXPRESSION "Hello from (divide|phelloworld)!|PyVM Initialized|Running function|Linker looked for libinit")

# gil_release: a Python thread started in one trampoline call keeps running
# while C works between calls, i.e. the linkstub parks the GIL when idle.
add_linkpy_test(gil_release LANG python UNIQTYPE)

# linkstub_cache: the compiled linkstub is cached by content hash, so a second
# process loading the same init library never invokes the compiler.
get_test_property(python_simple_divide ENVIRONMENT _simple_divide_env)
add_test(NAME python_linkstub_cache
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_linkstub_cache.sh"
            $<TARGET_FILE:python_simple_divide_main>)
set_tests_properties(python_linkstub_cache PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")

# simple_divide_prelinked_audited: the prelinked program run under the
# auditor anyway, with the plain test's environment: the auditor matches
# libinit.so by name and hands the loader its own linkstub, which a fresh
# cache directory then holds.
add_test(NAME python_simple_divide_prelinked_audited
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_prelinked_audited.sh"
            $<TARGET_FILE:python_simple_divide_prelinked_main>)
set_tests_properties(python_simple_divide_prelinked_audited PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide_prelinked"
    ENVIRONMENT "${_simple_divide_env}")

# linkpygen_*: what linkpygen does with a stub library without DWARF, a
# compile that fails and an output directory with a space in its name.
linkstub_build_cmd(_simple_divide_cmd CALLEE python
    INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/simple_divide/include")
foreach(_case no_dwarf compile_failure usage_error output_is_input no_template no_init keep_source workdir_clean output_space)
    add_test(NAME linkpygen_${_case}
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_linkpygen_errors.sh" ${_case}
                $<TARGET_FILE:linkpygen> $<TARGET_FILE:python_simple_divide_init>
                "${LINKPY_TEMPLATE}" "${_simple_divide_cmd}")
endforeach()

# refused_types: the tagged structs, unions and functions a stub header may not use.
linkstub_build_cmd(_refused_types_cmd CALLEE python)
add_test(NAME linkpygen_refused_types
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_refused_types.sh"
            $<TARGET_FILE:pystubgen> $<TARGET_FILE:linkpygen> "${LINKPY_TEMPLATE}" "${CMAKE_C_COMPILER}"
            "${LINKPY_ROOT}/lua/template_host_lua.cpp" "${LINKPY_ROOT}/include" "${_refused_types_cmd}")

find_program(LINKPY_CLANG NAMES clang clang-21 clang-18 clang-16 clang-15 HINTS "${LINKPY_ALASKA_DIR}/opt/llvm/bin")
if(NOT LINKPY_CLANG)
    set(LINKPY_CLANG "")
endif()
# types_tool: what linkpytypes reads from the header of a Python module.
add_test(NAME python_types_tool
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_types_tool.sh"
            "${LINKPY_DIST_DIR}/linkpytypes" "${CMAKE_C_COMPILER}" "${LINKPY_ROOT}/include" "${LINKPY_CLANG}")
# types_hints: what it makes of the type hints in the module itself.
add_test(NAME python_types_hints
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_types_hints.sh"
            "${LINKPY_DIST_DIR}/linkpytypes" "${CMAKE_C_COMPILER}" "${LINKPY_ROOT}/include" "${PYTHON}")

# prelink_missing_function: linkpygen checks the Python functions as the
# auditor does, unless --no-check.
add_test(NAME python_prelink_missing_function
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_prelink_missing_function.sh"
            $<TARGET_FILE:linkpygen> $<TARGET_FILE:python_simple_divide_init>
            "${LINKPY_TEMPLATE}" "${_simple_divide_cmd}")
set_tests_properties(python_prelink_missing_function PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide")

# prelink_same_source: the auditor's cached linkstub.cpp and linkpygen's are
# byte-identical, run in struct_arg's work directory with its environment.
get_test_property(python_struct_arg ENVIRONMENT _struct_arg_env)
add_test(NAME python_prelink_same_source
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_prelink_same_source.sh"
            $<TARGET_FILE:linkpygen> $<TARGET_FILE:python_struct_arg_main> python)
set_tests_properties(python_prelink_same_source PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/struct_arg"
    ENVIRONMENT "${_struct_arg_env}")

# environ_moved: the host rewrites its environment strings (process-title
# style) before loading the init library; the auditor must have captured its
# settings at process start.
add_linkpy_test(environ_moved LANG python DLOPEN)

# env_after_load: the host sets PYTHONPATH only after loading the init
# library, so the linkstub's interpreter must start at the first call, not
# at load time (the module is only reachable through that PYTHONPATH).
add_linkpy_test(env_after_load LANG python DLOPEN UNIQTYPE)
# Nothing is reachable at load time, so the link-time check is off.
set_property(TEST python_env_after_load APPEND PROPERTY ENVIRONMENT
    "LATE_MODULE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/env_after_load/elsewhere" "LINKPY_CHECK=0")

# init_lib_dir: the Python module sits next to libinit.so (copied there at
# configure time), with no PYTHONPATH pointing at it: the init library's
# directory must be on the module search path.
add_linkpy_test(init_lib_dir LANG python PRELINK UNIQTYPE)
file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/init_lib_dir/beside/beside.py"
     DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/init_lib_dir")
file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/init_lib_dir/beside/beside.py"
     DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/init_lib_dir_prelinked")
# prelink_moved: the prelinked linkstub finds its module in the directory it
# is loaded from, not the one it was built in.
add_test(NAME python_prelink_moved
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_prelink_moved.sh"
            $<TARGET_FILE:python_init_lib_dir_prelinked_main>
            "${CMAKE_CURRENT_BINARY_DIR}/init_lib_dir_prelinked/libinit.so")

# no_signal_handlers: the embedded interpreter leaves the host's signal
# dispositions alone (Py_InitializeEx(0)).
add_linkpy_test(no_signal_handlers LANG python UNIQTYPE)

# linkstub_cache_untrusted: a cache entry writable by others is not loaded.
# linkstub_cache_nohome: without LINKPY_CACHE_DIR and HOME the cache still
# works, under a per-user directory in TMPDIR.
add_test(NAME python_linkstub_cache_untrusted
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_linkstub_cache_untrusted.sh"
            $<TARGET_FILE:python_simple_divide_main>)
add_test(NAME python_linkstub_cache_nohome
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_linkstub_cache_nohome.sh"
            $<TARGET_FILE:python_simple_divide_main>)
set_tests_properties(python_linkstub_cache_untrusted python_linkstub_cache_nohome PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")

# concurrent_first_call: eight threads make their first call together.
add_linkpy_test(concurrent_first_call LANG python UNIQTYPE)

# no_src_dir: run from a directory without src/; the module sits beside the
# init library; the relative "src" entry must not be on sys.path.
add_linkpy_test(no_src_dir LANG python UNIQTYPE)
file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/no_src_dir/beside/nosrc.py"
     DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/no_src_dir")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/no_src_dir/elsewhere")
set_tests_properties(python_no_src_dir PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/no_src_dir/elsewhere")

# environ_huge: an oversized environment entry is skipped with a notice.
# linkstub_cache_key: the key covers the prebuilt marshaller object; stale
# entries are evicted. linkstub_cache_bigfile: a large file the build command
# names (the Python library) is keyed by size and mtime, and a new mtime
# misses. linkstub_cache_concurrent: one compile for several processes
# starting together.
foreach(check environ_huge linkstub_cache_key linkstub_cache_bigfile linkstub_cache_concurrent)
    add_test(NAME python_${check}
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_${check}.sh"
                $<TARGET_FILE:python_simple_divide_main>)
    set_tests_properties(python_${check} PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
        ENVIRONMENT "${_simple_divide_env}")
endforeach()

# missing_function: a stub whose Python function does not exist refuses the
# load, whether the init library is a start-up dependency or dlopen()ed.
foreach(_fixture simple_divide dlopen_divide)
    if(_fixture STREQUAL simple_divide)
        set(_t python_missing_function)
    else()
        set(_t python_missing_function_dlopen)
    endif()
    get_test_property(python_${_fixture} ENVIRONMENT _fixture_env)
    add_test(NAME ${_t}
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_missing_function.sh"
                $<TARGET_FILE:python_${_fixture}_main>)
    set_tests_properties(${_t} PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_fixture}"
        ENVIRONMENT "${_fixture_env}")
endforeach()
# missing_function_warm: the check runs on a linkstub cache hit too, so a
# function deleted after a run that stored the linkstub is still caught.
add_test(NAME python_missing_function_warm
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_missing_function_warm.sh"
            $<TARGET_FILE:python_simple_divide_main>)
set_tests_properties(python_missing_function_warm PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")
# missing_function_cwd: a module only in the working directory is refused, as
# the linkstub's interpreter would not find it.
add_test(NAME python_missing_function_cwd
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_missing_function_cwd.sh"
            $<TARGET_FILE:python_simple_divide_main>)
set_tests_properties(python_missing_function_cwd PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")
# check_cache: a start whose check is recorded and unchanged runs no
# interpreter; a shadowing module invalidates the record.
add_test(NAME python_check_cache
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_check_cache.sh"
            $<TARGET_FILE:python_simple_divide_main>)
set_tests_properties(python_check_cache PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env};LINKPY_TEST_PYTHON=${PYTHON}")
# no_build_id: an auditor without a build-id warns, on every start, that it
# hashes its whole file for the linkstub cache key.
add_test(NAME python_no_build_id
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_no_build_id.sh"
            $<TARGET_FILE:python_simple_divide_main> "${CMAKE_OBJCOPY}")
set_tests_properties(python_no_build_id PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")

# linkstub_pch: the JIT compile loads the precompiled header its build command
# pre-includes (linker/linkstub.cmake), not silently parsing every header
# again; lua_linkstub_pch and cross_linkstub_pch check the other two flavours.
add_test(NAME python_linkstub_pch
    COMMAND sh "${LINKPY_TESTS_DIR}/check_linkstub_pch.sh" $<TARGET_FILE:python_simple_divide_main>)
set_tests_properties(python_linkstub_pch PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")

# uq_no_preload: without the liballocs preload no stub function has a type, so
# the uniqtype libinit.so refuses to load, naming the function and the fix.
if(LINKPY_UNIQTYPE)
    get_test_property(python_simple_divide_uniqtype ENVIRONMENT _uq_env)
    list(FILTER _uq_env EXCLUDE REGEX "^LD_PRELOAD=")
    add_test(NAME python_uq_no_preload
        COMMAND sh "${LINKPY_TESTS_DIR}/uniqtype/check_refused.sh"
                "^linkpy: ERROR: [a-z]+\\.[a-z]+: no liballocs type for this function; run with LD_PRELOAD="
                $<TARGET_FILE:python_simple_divide_uniqtype_main>)
    set_tests_properties(python_uq_no_preload PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide_uniqtype"
        ENVIRONMENT "${_uq_env}")

    # uq_missing_function: the link-time check refuses a start-up library
    # whose function is missing; a dlopen()ed one's refusal is the loader's
    # (linkpy_uq_bind_pending), so a call into it aborts with the same report.
    # _lazy: the dlopen()ed one through the lazy fallback, whose first call
    # refuses the call into it.
    foreach(_mode refused first_call lazy)
        set(_fixture dlopen_divide)
        if(_mode STREQUAL refused)
            set(_t python_uq_missing_function)
            set(_fixture simple_divide)
        elseif(_mode STREQUAL first_call)
            set(_t python_uq_missing_function_dlopen)
        else()
            set(_t python_uq_missing_function_lazy)
        endif()
        get_test_property(python_${_fixture}_uniqtype ENVIRONMENT _fixture_env)
        if(_mode STREQUAL lazy)
            list(APPEND _fixture_env LINKPY_UQ_FORCE_LAZY=1)
        endif()
        add_test(NAME ${_t}
            COMMAND sh "${LINKPY_TESTS_DIR}/uniqtype/check_missing_function_uq.sh" py ${_mode}
                    $<TARGET_FILE:python_${_fixture}_uniqtype_main>)
        set_tests_properties(${_t} PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_fixture}_uniqtype"
            ENVIRONMENT "${_fixture_env}")
    endforeach()

    # simple_divide_uniqtype_audited: the uniqtype twin run under the auditor
    # too, with the plain test's environment: the auditor leaves a uniqtype
    # libinit.so to load as itself, so it compiles nothing into a fresh cache.
    get_test_property(python_simple_divide_uniqtype ENVIRONMENT _uq_audited_env)
    list(FILTER _uq_audited_env EXCLUDE REGEX "^LINKPY_CACHE_DIR=")
    set(_audit_env "${_simple_divide_env}")
    list(FILTER _audit_env EXCLUDE REGEX "^LINKPY_CACHE_DIR=")
    add_test(NAME python_simple_divide_uniqtype_audited
        COMMAND ${CMAKE_COMMAND} -DMAIN=$<TARGET_FILE:python_simple_divide_uniqtype_main>
                "-DCACHE=${CMAKE_CURRENT_BINARY_DIR}/simple_divide_uniqtype/audited-cache"
                "-DEXPECT=Result: 2" -P "${LINKPY_TESTS_DIR}/uniqtype/check_audited.cmake")
    set_tests_properties(python_simple_divide_uniqtype_audited PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide_uniqtype"
        ENVIRONMENT "${_uq_audited_env};${_audit_env}")

    # uq_audit_cache_cwd: the auditor's answer for ./libinit.so in the twin's
    # directory is not reused for the plain test's, after a chdir.
    add_executable(python_uq_audit_cache_cwd "${LINKPY_TESTS_DIR}/uniqtype/audit_cache_cwd/main.c")
    target_link_libraries(python_uq_audit_cache_cwd PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(python_uq_audit_cache_cwd python_simple_divide_uniqtype_init python_simple_divide_init)
    set(_no_audit_env "${_simple_divide_env}")
    list(FILTER _no_audit_env EXCLUDE REGEX "^LD_AUDIT=")
    add_test(NAME python_uq_audit_cache_cwd
        COMMAND python_uq_audit_cache_cwd $<TARGET_FILE:audit>
                "${CMAKE_CURRENT_BINARY_DIR}/simple_divide_uniqtype" "${CMAKE_CURRENT_BINARY_DIR}/simple_divide")
    set_tests_properties(python_uq_audit_cache_cwd PROPERTIES ENVIRONMENT "${_no_audit_env}")

    # The twins' share of their plain tests' set-up above.
    set_property(TEST python_env_after_load_uniqtype APPEND PROPERTY ENVIRONMENT
        "LATE_MODULE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/env_after_load/elsewhere" "LINKPY_CHECK=0")
    # Its dlopen("libinit.so") is the auditor's to redirect in the plain test.
    # Not main's rpath: liballocs' dlopen wrapper is the caller the loader sees.
    set_property(TEST python_env_after_load_uniqtype APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "LD_LIBRARY_PATH=path_list_append:${CMAKE_CURRENT_BINARY_DIR}/env_after_load_uniqtype")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/init_lib_dir/beside/beside.py"
         DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/init_lib_dir_uniqtype")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/no_src_dir/beside/nosrc.py"
         DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/no_src_dir_uniqtype")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/no_src_dir_uniqtype/elsewhere")
    set_tests_properties(python_no_src_dir_uniqtype PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/no_src_dir_uniqtype/elsewhere")
endif()

# tagged_return: a tagged struct (an enum and a union) filled from the type of
# the Python value; an exception is its error tag. tagged_messages: what stderr says.
add_linkpy_test(tagged_return LANG python PRELINK)
get_test_property(python_tagged_return ENVIRONMENT _tagged_return_env)
add_test(NAME python_tagged_messages
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_tagged_return_main>
            "^linkpy: ERROR: mytest\\.get: no arm of its return type takes a Python str$"
            "^linkpy: ERROR: mytest\\.get_tiny: no arm of its return type takes a Python NoneType$"
            "^ValueError: boom$" "^SystemExit: 3$" "^OverflowError: "
            "^linkpy: ERROR: linkpy_release: not something LinkPy returned$"
            "^AttributeError: module 'mytest' has no attribute 'gone'")
set_tests_properties(python_tagged_messages PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tagged_return"
    ENVIRONMENT "${_tagged_return_env}")

# tagged_libffi_unneeded: only a linkstub with a function pointer loads libffi.
add_test(NAME python_tagged_libffi_unneeded
    COMMAND sh -c "readelf -d \"$1\" | grep NEEDED && ! readelf -d \"$1\" | grep libffi" sh
            "${CMAKE_CURRENT_BINARY_DIR}/tagged_return_prelinked/libinit.so")

# iter_return: a Python iterable or callable returned as a C function pointer,
# until linkpy_release. tagged_no_libffi: a linkstub without one needs no libffi.
if(LINKPY_FFI_LIB)
    add_linkpy_test(iter_return LANG python PRELINK)
    get_test_property(python_iter_return ENVIRONMENT _iter_return_env)
    add_test(NAME python_iter_messages
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_iter_return_main>
                "^linkpy: ERROR: linkpy_release: not something LinkPy returned$"
                "^linkpy: ERROR: streams\\.open_stream: an item is None$"
                "^linkpy: ERROR: streams\\.open_stream: no arm of its return type takes a Python str$"
                "^linkpy: ERROR: streams\\.get_op: no arm of its return type takes a Python list$"
                "^ValueError: midway$" "^SystemExit: 3$" "^RuntimeError: close failed$")
    set_tests_properties(python_iter_messages PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/iter_return"
        ENVIRONMENT "${_iter_return_env}")

    string(REPLACE " ${LINKSTUB_FFI_LIBS}" "" _no_libffi_env "${_tagged_return_env}")
    list(FILTER _no_libffi_env EXCLUDE REGEX "^LINKPY_CACHE_DIR=")
    add_test(NAME python_tagged_no_libffi COMMAND python_tagged_return_main)
    set_tests_properties(python_tagged_no_libffi PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tagged_return"
        ENVIRONMENT "LINKPY_CACHE_DIR=${CMAKE_CURRENT_BINARY_DIR}/no_libffi_cache;${_no_libffi_env}")

    # wsgi_return: a WSGI application's return value handed to C as it is, and
    # pumped there; also from several threads.
    add_linkpy_test(wsgi_return LANG python PRELINK)
    target_link_libraries(python_wsgi_return_main PRIVATE pthread)
    target_link_libraries(python_wsgi_return_prelinked_main PRIVATE pthread)
    add_linkpy_test(bench_iter LANG python)

    # dlfcn: Python modules through dlopen, dlsym and dlclose, and ordinary
    # libraries beside them. dlfcn_messages: what stderr says.
    add_linkpy_test(dlfcn LANG python PRELINK)
    add_library(dlfcn_helper SHARED dlfcn/lib/helper.c)
    set_target_properties(dlfcn_helper PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dlfcn_lib")
    foreach(_main python_dlfcn_main python_dlfcn_prelinked_main)
        target_link_libraries(${_main} PRIVATE pthread ${CMAKE_DL_LIBS})
        target_link_options(${_main} PRIVATE "-Wl,--enable-new-dtags,-rpath,${CMAKE_CURRENT_BINARY_DIR}/dlfcn_lib")
        add_dependencies(${_main} dlfcn_helper)
    endforeach()
    get_test_property(python_dlfcn ENVIRONMENT _dlfcn_env)
    add_test(NAME python_dlfcn_messages
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_dlfcn_main>
                "^ModuleNotFoundError: No module named 'missing'$" "^ValueError: not today$" "^ValueError: boom$")
    set_tests_properties(python_dlfcn_messages PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dlfcn"
        ENVIRONMENT "${_dlfcn_env}")
    # dlfcn_cxx: the headers in C++.
    add_test(NAME python_dlfcn_cxx
        COMMAND ${CMAKE_CXX_COMPILER} -std=c++17 -Wall -Wextra -Werror -fsyntax-only "-I${LINKPY_ROOT}/include"
                "${CMAKE_CURRENT_SOURCE_DIR}/dlfcn/lib/header.cpp")
    # dlfcn_types: a stub library with types and no functions.
    add_linkpy_test(dlfcn_types LANG python PRELINK)

    # typed_dlsym: functions of the types in the modules' own headers. The modules are
    # copied, as their type libraries go beside them.
    add_linkpy_test(typed_dlsym LANG python PRELINK)
    set(_from "${CMAKE_CURRENT_SOURCE_DIR}/typed_dlsym/modules")
    set(_modules "${CMAKE_CURRENT_BINARY_DIR}/typed dlsym modules")
    file(GLOB_RECURSE _files RELATIVE "${_from}" CONFIGURE_DEPENDS "${_from}/*.py")
    foreach(_file ${_files})
        configure_file("${_from}/${_file}" "${_modules}/${_file}" COPYONLY)
    endforeach()
    file(WRITE "${_modules}/broken.py-types.so" "not a library\n")
    foreach(_module app both replaced stale shop/__init__ shop/web)
        string(MAKE_C_IDENTIFIER "typed_dlsym_${_module}" _target)
        linkpy_types(${_target} HEADER "${_from}/${_module}.py.h" OUTPUT "${_modules}/${_module}.py-types.so"
            INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/typed_dlsym/include"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/typed_dlsym/include/helper.py.h")
    endforeach()
    foreach(_module old foreign)
        add_library(typed_dlsym_${_module} MODULE typed_dlsym/modules/${_module}.c)
        target_include_directories(typed_dlsym_${_module} PRIVATE "${PYCALLOCS_COMMON_DIR}")
        set_target_properties(typed_dlsym_${_module} PROPERTIES
            PREFIX "" OUTPUT_NAME "${_module}.py-types" SUFFIX ".so" LIBRARY_OUTPUT_DIRECTORY "${_modules}")
    endforeach()
    foreach(_test python_typed_dlsym python_typed_dlsym_prelinked)
        target_link_libraries(${_test}_main PRIVATE pthread)
        set_property(TEST ${_test} APPEND PROPERTY ENVIRONMENT "PYTHONPATH=${_modules}")
    endforeach()
    get_test_property(python_typed_dlsym ENVIRONMENT _typed_env)
    add_test(NAME python_typed_dlsym_messages
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_typed_dlsym_main>
                "^linkpy: ERROR: linkpy_release: not something LinkPy returned$")
    set_tests_properties(python_typed_dlsym_messages PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/typed_dlsym" ENVIRONMENT "${_typed_env}")

    # typed_hints: as typed_dlsym, with the types from the hints in the module.
    add_linkpy_test(typed_hints LANG python PRELINK)
    set(_from "${CMAKE_CURRENT_SOURCE_DIR}/typed_hints")
    set(_modules "${CMAKE_CURRENT_BINARY_DIR}/typed hints modules")
    foreach(_file app.py lib/types.py)
        configure_file("${_from}/modules/${_file}" "${_modules}/${_file}" COPYONLY)
    endforeach()
    linkpy_types(typed_hints_app MODULE "${_modules}/app.py" OUTPUT "${_modules}/app.py-types.so"
        INCLUDE_DIRS "${_from}/include"
        DEPENDS "${_from}/include/helper.py.h" "${_from}/include/lib.types.py.h" "${_modules}/lib/types.py")
    foreach(_test python_typed_hints python_typed_hints_prelinked)
        set_property(TEST ${_test} APPEND PROPERTY ENVIRONMENT "PYTHONPATH=${_modules}")
    endforeach()

    # method_structs: Python objects as structs of their methods.
    add_linkpy_test(method_structs LANG python PRELINK)
    target_link_libraries(python_method_structs_main PRIVATE pthread)
    target_link_libraries(python_method_structs_prelinked_main PRIVATE pthread)

    # held_self: Python holds the memory that linkpy_self points to; messages: memory that
    # cannot be held, and without the extension.
    if(LINKPY_BYREF_TESTS)
        add_linkpy_test(held_self LANG python PRELINK)
        get_test_property(python_held_self ENVIRONMENT _held_plain_env)
        foreach(_test python_held_self python_held_self_prelinked)
            target_compile_options(${_test}_main PRIVATE -g)
            linkpy_run_with_allocs(${_test})
        endforeach()
        add_linkpy_alaska_twin(held_self ALLOCS)
        get_test_property(python_held_self ENVIRONMENT _held_env)
        add_test(NAME python_held_self_messages
            COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_held_self_main>
                    "^linkpy: ERROR: app\\.drops: argument 1: ValueError: 0x[0-9a-f]* is no block of the heap that can be held$")
        set_tests_properties(python_held_self_messages PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/held_self" ENVIRONMENT "${_held_env}")
        add_test(NAME python_held_self_no_allocs
            COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_held_self_main>
                    "^linkpy: ERROR: app\\.drops: argument 1: linkpy_self needs the allocs module of pycallocs, run under liballocs (ModuleNotFoundError: ")
        set_tests_properties(python_held_self_no_allocs PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/held_self" ENVIRONMENT "${_held_plain_env};HELD_SELF_FAILS=1")
    endif()

    # python_home: linkpy_python_home with a venv, an installation, a directory that is
    # neither, too late, and not at all.
    add_linkpy_test(python_home LANG python PRELINK)
    set(_venv "${CMAKE_CURRENT_BINARY_DIR}/python_home_venv")
    execute_process(COMMAND ${PYTHON} -c "import sys; print(sys.base_prefix)"
        OUTPUT_VARIABLE _installation OUTPUT_STRIP_TRAILING_WHITESPACE)
    add_custom_target(python_home_venv ALL
        COMMAND ${PYTHON} -m venv --without-pip "${_venv}"
        COMMAND sh -c "echo 'name = \"in the venv\"' > \"$(echo ${_venv}/lib/python*/site-packages)/only_here.py\""
        VERBATIM)
    foreach(_test python_python_home python_python_home_prelinked)
        get_test_property(${_test} ENVIRONMENT _home_env)
        get_test_property(${_test} WORKING_DIRECTORY _home_dir)
        foreach(_case "late:/" "wrong:${CMAKE_CURRENT_SOURCE_DIR}" "installation:${_installation}" "none:/")
            string(REGEX REPLACE ":.*" "" _name "${_case}")
            string(REGEX REPLACE "^[^:]*:" "" _home "${_case}")
            add_test(NAME ${_test}_${_name} COMMAND ${_test}_main)
            set_tests_properties(${_test}_${_name} PROPERTIES WORKING_DIRECTORY "${_home_dir}"
                ENVIRONMENT "${_home_env};HOME_CASE=${_name};HOME_DIR=${_home}")
        endforeach()
        set_tests_properties(${_test} PROPERTIES ENVIRONMENT "${_home_env};HOME_CASE=venv;HOME_DIR=${_venv}")
    endforeach()

    # by_reference: pointers to structs in casts and in functions that are returned
    # lend C's memory. The program is built by the plain compiler; liballocs has its
    # types from its debugging information. by_reference_no_allocs and _no_types: what
    # stderr says without the extension, and without those types.
    if(LINKPY_BYREF_TESTS)
        add_linkpy_test(by_reference LANG python PRELINK)
        foreach(_test python_by_reference python_by_reference_prelinked)
            target_compile_options(${_test}_main PRIVATE -g)
            target_link_libraries(${_test}_main PRIVATE pthread)
            linkpy_run_with_allocs(${_test})
        endforeach()
        add_linkpy_alaska_twin(by_reference ALLOCS)
        get_test_property(python_by_reference ENVIRONMENT _ref_env)
        set(_ref_env "${_ref_env};BY_REFERENCE_FAILS=1")
        set(_no_allocs "by reference needs the allocs module of pycallocs, run under liballocs (ModuleNotFoundError: ")
        set(_no_types "ValueError: liballocs has no type 'struct point'$")
        foreach(_case allocs types)
            add_test(NAME python_by_reference_no_${_case}
                COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_by_reference_main>
                        "^linkpy: ERROR: app\\.read_point: argument 1: ${_no_${_case}}")
        endforeach()
        list(FILTER _ref_env EXCLUDE REGEX "^META_BASE=")
        set_tests_properties(python_by_reference_no_types PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/by_reference" ENVIRONMENT "${_ref_env};META_BASE=/nonexistent")
        list(FILTER _ref_env EXCLUDE REGEX "^(PYTHONPATH|LD_PRELOAD)=")
        set_tests_properties(python_by_reference_no_allocs PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/by_reference" ENVIRONMENT "${_ref_env}")
    endif()
endif()

# callback: C functions passed to Python as callables, their arguments, results
# and errors. callback_messages: linkpy_raise with nothing to raise in.
add_linkpy_test(callback LANG python PRELINK)
get_test_property(python_callback ENVIRONMENT _callback_env)
add_test(NAME python_callback_messages
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_callback_main>
            "^linkpy: ERROR: linkpy_raise: not in a function called from Python$")
set_tests_properties(python_callback_messages PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/callback"
    ENVIRONMENT "${_callback_env}")

# values: text, bytes, lists, dicts and tagged structs from C to Python, and
# back from C functions. values_messages: where in an argument a value is.
add_linkpy_test(values LANG python PRELINK)
get_test_property(python_values ENVIRONMENT _values_env)
add_test(NAME python_values_messages
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_values_main>
            "^linkpy: ERROR: values\\.show_text: argument 1: a NULL pointer with a length of 1$"
            "^linkpy: ERROR: values\\.show_bytes: argument 1: a length of -1$"
            "^linkpy: ERROR: values\\.show_odds: argument 1, item 0: TypeError: .*unhashable type: 'list'"
            "^linkpy: ERROR: values\\.show_value: argument 1: its tag is 9, which no arm has$"
            "^linkpy: ERROR: values\\.show_table: argument 1, item 3, member 'value': its tag is the error$")
set_tests_properties(python_values_messages PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/values"
    ENVIRONMENT "${_values_env}")

# messages: dicts where C functions take structs, with keys that may be missing, and what
# else Python may pass for structs, arrays and bytes.
add_linkpy_test(messages LANG python PRELINK)
add_linkpy_alaska_twin(messages)

# str_len: linkpy_str, and a pointer and its linkpy_len as one value among members
# and parameters.
add_linkpy_test(str_len LANG python PRELINK)
add_linkpy_alaska_twin(str_len)

# lent_bytes: const data in a result is that of Python's bytes object itself.
add_linkpy_test(lent_bytes LANG python PRELINK)
add_linkpy_alaska_twin(lent_bytes)
get_test_property(python_lent_bytes ENVIRONMENT _lent_env)
add_test(NAME python_lent_bytes_messages
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_lent_bytes_main>
            "^linkpy: ERROR: linkpy_release: not something LinkPy returned$"
            "^linkpy: ERROR: lent\\.body: no arm of its return type takes a Python int$")
set_tests_properties(python_lent_bytes_messages PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lent_bytes"
    ENVIRONMENT "${_lent_env}")

# object: a struct of C functions and their void *self as a Python object.
add_linkpy_test(object LANG python PRELINK)
get_test_property(python_object ENVIRONMENT _object_env)
add_test(NAME python_object_messages
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_tagged_messages.sh" $<TARGET_FILE:python_object_main>
            "^linkpy: ERROR: objects\\.run: argument 2: its function 'readline' is NULL$")
set_tests_properties(python_object_messages PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/object"
    ENVIRONMENT "${_object_env}")

# thread_local: a thread of C's keeps its threading.local data from call to
# call, and drops it when it ends.
add_linkpy_test(thread_local LANG python PRELINK)
target_link_libraries(python_thread_local_main PRIVATE pthread)
target_link_libraries(python_thread_local_prelinked_main PRIVATE pthread)
