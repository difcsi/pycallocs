# Cross-language (VM host -> VM callee) fixtures, registered through
# add_linkpy_cross_test (tests/linker/tests.cmake). The whole directory is only
# added when Lua was found (linker/CMakeLists.txt): every combination needs Lua
# on one side or the other.

add_linkpy_cross_test(py_calls_lua_divide HOST python CALLEE lua UNIQTYPE)
add_linkpy_cross_test(py_calls_lua_point HOST python CALLEE lua PRELINK UNIQTYPE)
add_linkpy_cross_test(lua_calls_py_divide HOST lua CALLEE python UNIQTYPE)
add_linkpy_cross_test(lua_calls_py_point HOST lua CALLEE python PRELINK UNIQTYPE)
# The uniqtype twins' hosts given arguments that do not convert: an error
# each, and the next call works.
if(LINKPY_UNIQTYPE)
    set(_uq_arg_regex "refused: linkpy: shapes\\.make_point: argument 1: expected an int[^\n]* for a C integer, got str[^\n]*\nrefused: linkpy: shapes\\.describe: argument 1: field 'x': expected an int[^\n]* for a C integer, got str[^\n]*\nrefused: linkpy: shapes\\.make_point expects 2 argument\\(s\\)\n.*then 7\n")
    foreach(_route py_calls_lua_point lua_calls_py_point)
        get_test_property(cross_${_route}_uniqtype ENVIRONMENT _uq_env)
        get_test_property(cross_${_route}_uniqtype WORKING_DIRECTORY _uq_dir)
        if(_route STREQUAL py_calls_lua_point)
            set(_uq_cmd "${PYTHON}" "${LINKPY_TESTS_DIR}/uniqtype/host_arg_error/app.py")
        else()
            set(_uq_cmd "${LINKPY_LUA_INTERP}" "${LINKPY_TESTS_DIR}/uniqtype/host_arg_error/app.lua")
        endif()
        add_test(NAME cross_${_route}_arg_error COMMAND ${_uq_cmd})
        set_tests_properties(cross_${_route}_arg_error PROPERTIES
            WORKING_DIRECTORY "${_uq_dir}" ENVIRONMENT "${_uq_env}"
            PASS_REGULAR_EXPRESSION "${_uq_arg_regex}")
    endforeach()
    # linkpy.py's handling of _linkpy_uq: a broken one, a library not there
    # yet, a refusal raised again (py_calls_lua_reject_ptr's library).
    get_test_property(cross_py_calls_lua_point_uniqtype ENVIRONMENT _uq_env)
    get_test_property(cross_py_calls_lua_point_uniqtype WORKING_DIRECTORY _uq_dir)
    add_test(NAME cross_py_calls_lua_point_loader
        COMMAND "${PYTHON}" "${LINKPY_TESTS_DIR}/uniqtype/loader/app.py"
                "${CMAKE_CURRENT_BINARY_DIR}/py_calls_lua_reject_ptr_uniqtype/libinit.so")
    set_tests_properties(cross_py_calls_lua_point_loader PROPERTIES
        WORKING_DIRECTORY "${_uq_dir}" ENVIRONMENT "${_uq_env}"
        PASS_REGULAR_EXPRESSION "broken: linkpy: _linkpy_uq [^\n]*a bad build\n.*not loaded: OSError\n.*then 7\n.*refused again, afresh\n")
    # linkpy.lua's: a library not there yet.
    get_test_property(cross_lua_calls_py_point_uniqtype ENVIRONMENT _uq_env)
    get_test_property(cross_lua_calls_py_point_uniqtype WORKING_DIRECTORY _uq_dir)
    add_test(NAME cross_lua_calls_py_point_loader
        COMMAND "${LINKPY_LUA_INTERP}" "${LINKPY_TESTS_DIR}/uniqtype/loader/app.lua")
    set_tests_properties(cross_lua_calls_py_point_loader PROPERTIES
        WORKING_DIRECTORY "${_uq_dir}" ENVIRONMENT "${_uq_env}"
        PASS_REGULAR_EXPRESSION "not loaded: linkpy: ERROR: cannot load [^\n]*libinit\\.so: [^\n]*\n.*then 7\n")
endif()

# A Lua error in the callee is a RuntimeError in the Python host, and the
# module takes the next call.
add_linkpy_cross_test(py_calls_lua_raise HOST python CALLEE lua UNIQTYPE)
if(LINKPY_UNIQTYPE)
    # The host's text, then the good call's result. (The Lua error object goes
    # to stderr, as from a C host.)
    set_tests_properties(cross_py_calls_lua_raise_uniqtype PROPERTIES PASS_REGULAR_EXPRESSION
        "caught: linkpy: ERROR: raiser\\.halve: the call failed\nok\n")
endif()

# A Python exception in the callee is a Lua error in the Lua host, and the
# module takes the next call.
add_linkpy_cross_test(lua_calls_py_raise HOST lua CALLEE python UNIQTYPE)
if(LINKPY_UNIQTYPE)
    # The host's text, then the good call's result. (The traceback goes to
    # stderr, as from a C host.)
    set_tests_properties(cross_lua_calls_py_raise_uniqtype PROPERTIES PASS_REGULAR_EXPRESSION
        "caught: linkpy: ERROR: raiser\\.halve: the call failed\nok\n")
endif()

# linkstub_pch: the JIT compile loads the cross flavour's precompiled header,
# both VMs' headers (see python_linkstub_pch).
get_test_property(cross_py_calls_lua_divide ENVIRONMENT _py_calls_lua_divide_env)
add_test(NAME cross_linkstub_pch
    COMMAND sh "${LINKPY_TESTS_DIR}/check_linkstub_pch.sh"
            "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/py_calls_lua_divide/src/app.py")
set_tests_properties(cross_linkstub_pch PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/py_calls_lua_divide"
    ENVIRONMENT "${_py_calls_lua_divide_env}")

# py_backtrace: a debugger stopped in the native callee of a Python host sees
# the Python frames that made the call, then the native frames below Python.
# Only with a hosting Python that exports the native-call transition (the
# bytecode-keyed-unwinding CPython: docs/bytecode-unwind-poc) and with gdb.
execute_process(
    COMMAND "${PYTHON}" -c "import ctypes; ctypes.pythonapi._Py_CallNativeFromPython"
    RESULT_VARIABLE _transition_rc OUTPUT_QUIET ERROR_QUIET)
find_program(LINKPY_GDB gdb)
if(_transition_rc EQUAL 0 AND LINKPY_GDB)
    add_test(NAME cross_py_backtrace
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_py_backtrace.sh"
                "${LINKPY_GDB}" "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/py_backtrace/app.py")
    set_tests_properties(cross_py_backtrace PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/py_calls_lua_divide"
        ENVIRONMENT "${_py_calls_lua_divide_env}")
else()
    message(STATUS "linkpy: cross_py_backtrace skipped "
                   "(${PYTHON} has no _Py_CallNativeFromPython, or no gdb)")
endif()

# lua_backtrace: the same for a Lua host. Needs a Lua interpreter that exports
# lua_callnative (the bytecode-keyed-unwinding branch of contrib/lua):
# LINKPY_UNWIND_LUA_INTERP,
# by default the contrib/lua build when it has the entry point. Its headers
# are taken from beside it.
set(LINKPY_UNWIND_LUA_INTERP "" CACHE FILEPATH
    "Lua interpreter with the native-call transition (lua_callnative), for cross_lua_backtrace")
set(_unwind_lua "${LINKPY_UNWIND_LUA_INTERP}")
if(NOT _unwind_lua)
    set(_unwind_lua "${LINKPY_POLYLUA_INTERP}")
endif()
set(_lua_transition_rc 1)
if(EXISTS "${_unwind_lua}")
    execute_process(
        COMMAND sh -c "nm -D --defined-only \"$1\" | grep -q ' lua_callnative$'" sh "${_unwind_lua}"
        RESULT_VARIABLE _lua_transition_rc OUTPUT_QUIET ERROR_QUIET)
endif()
if(_lua_transition_rc EQUAL 0 AND LINKPY_GDB)
    get_filename_component(_unwind_lua_dir "${_unwind_lua}" DIRECTORY)
    add_linkpy_cross_test(lua_backtrace_run HOST lua CALLEE python
        FIXTURE lua_calls_py_divide
        LUA_INTERP "${_unwind_lua}"
        LUA_HOST_CFLAGS "-I${_unwind_lua_dir}")
    get_test_property(cross_lua_backtrace_run ENVIRONMENT _lua_backtrace_env)
    add_test(NAME cross_lua_backtrace
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_lua_backtrace.sh"
                "${LINKPY_GDB}" "${_unwind_lua}" "${CMAKE_CURRENT_SOURCE_DIR}/lua_backtrace/app.lua")
    set_tests_properties(cross_lua_backtrace PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lua_backtrace_run"
        ENVIRONMENT "${_lua_backtrace_env}")
else()
    message(STATUS "linkpy: cross_lua_backtrace skipped "
                   "(no Lua interpreter with lua_callnative, or no gdb)")
endif()

# Benchmark, not a behaviour test: prints `bench <workload>: <us> us/call` for
# the by-value route of tests/linker/bench/cross_bench.py and passes on exit
# code (the loop checks every warm-up result).
add_linkpy_cross_test(bench_lua_py HOST lua CALLEE python UNIQTYPE)

# Negative: a pointer parameter cannot cross the language boundary by default;
# the auditor must reject it before spending a JIT compile (asserted on the
# diagnostic via PASS_REGULAR_EXPRESSION -- the auditor exits nonzero),
# linkpygen before building the prelinked twin, and _linkpy_uq.register the
# uniqtype twin's.
add_linkpy_cross_test(py_calls_lua_reject_ptr HOST python CALLEE lua PRELINK UNIQTYPE
    PASS_REGEX "by-reference does not cross language boundaries")
# The uniqtype twin's library, refused, stays local, and a call from C into
# it then fails (linkpy_uq_refuse).
if(LINKPY_UNIQTYPE)
    get_test_property(cross_py_calls_lua_reject_ptr_uniqtype ENVIRONMENT _uq_env)
    get_test_property(cross_py_calls_lua_reject_ptr_uniqtype WORKING_DIRECTORY _uq_dir)
    add_test(NAME cross_py_calls_lua_reject_ptr_from_c
        COMMAND "${PYTHON}" "${LINKPY_TESTS_DIR}/uniqtype/byref_refused/app.py")
    set_tests_properties(cross_py_calls_lua_reject_ptr_from_c PROPERTIES
        WORKING_DIRECTORY "${_uq_dir}" ENVIRONMENT "${_uq_env}"
        PASS_REGULAR_EXPRESSION "ImportError: linkpy: ERROR: cross-language call shapes\\.bump: [^\n]*by-reference does not cross[^\n]*\nnot global\n.*linkpy: ERROR: shapes\\.bump: the Python host refused its stub library: cross-language call shapes\\.bump: [^\n]*by-reference does not cross.*call refused\n")
endif()

# By-reference crossing (LINKPY_CROSS_BYREF=1): the host VM's proxy hands its
# address through the C trampoline and the callee VM re-proxies it -- one live
# C object, two VMs. Needs the liballocs runtime + both proxy extensions, so
# gated like the C-host byref tests.
if(LINKPY_BYREF_TESTS)
    add_linkpy_cross_test(py_calls_lua_bump HOST python CALLEE lua BYREF UNIQTYPE)
    add_linkpy_cross_test(lua_calls_py_bump HOST lua CALLEE python BYREF UNIQTYPE)
    add_linkpy_cross_test(lua_calls_py_byref_edges HOST lua CALLEE python BYREF UNIQTYPE)

    # _with_uq_module: the JIT tests again with the uniqtype host module
    # reachable, as in an install that has it. linkpy then opens the init
    # library through it first (RTLD_LOCAL, to tell whether it is
    # uniqtype-mode), and the linkstub must still be made global after.
    if(LINKPY_UNIQTYPE)
        foreach(_t lua_calls_py_bump py_calls_lua_bump)
            get_test_property(cross_${_t} ENVIRONMENT _env)
            get_test_property(cross_${_t} WORKING_DIRECTORY _dir)
            if(_t MATCHES "^lua")
                set(_from "LUA_CPATH=${LINKPY_LUAPROXY_DIR}/?.so")
                set(_to "${_from}\\;${LINKPY_UQ_LUA_DIR}/?.so")
                set(_run "${LINKPY_LUA_INTERP}" "${CMAKE_CURRENT_SOURCE_DIR}/${_t}/src/app.lua")
            else()
                set(_from "PYTHONPATH=${LINKPY_ROOT}/cpython:")
                set(_to "${_from}${LINKPY_UQ_PYTHON_DIR}:")
                set(_run "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/${_t}/src/app.py")
            endif()
            string(REPLACE "${_from}" "${_to}" _uq_env "${_env}")
            if(_uq_env STREQUAL _env)
                message(FATAL_ERROR "cross_${_t}_with_uq_module: no ${_from} in its environment")
            endif()
            add_test(NAME cross_${_t}_with_uq_module COMMAND ${_run})
            set_tests_properties(cross_${_t}_with_uq_module PROPERTIES
                WORKING_DIRECTORY "${_dir}" ENVIRONMENT "${_uq_env}")
            # One at a time with the plain test: they share its directory and
            # linkstub cache.
            set_property(TEST cross_${_t} cross_${_t}_with_uq_module
                APPEND PROPERTY RESOURCE_LOCK "cross_${_t}_dir")
        endforeach()
    endif()

    # Benchmarks (tests/linker/bench/cross_bench.py): one by-reference app,
    # run under stock Lua with the luaproxy extension and under the contrib/lua
    # fork, where the object handed over is a native foreign value.
    add_linkpy_cross_test(bench_lua_py_ref HOST lua CALLEE python BYREF UNIQTYPE)
    if(EXISTS "${LINKPY_POLYLUA_INTERP}")
        add_linkpy_cross_test(bench_lua_py_native HOST lua CALLEE python BYREF
            FIXTURE bench_lua_py_ref
            LUA_INTERP "${LINKPY_POLYLUA_INTERP}"
            LUA_HOST_CFLAGS "-I${PYCALLOCS_ROOT}/contrib/lua -DLUA_USE_LIBALLOCS")
    else()
        message(STATUS "linkpy: cross_bench_lua_py_native skipped (no ${LINKPY_POLYLUA_INTERP})")
    endif()
    add_subdirectory("${LINKPY_TESTS_DIR}/bench/proxy" bench_proxy)
else()
    message(STATUS "linkpy: cross by-reference tests disabled; "
                   "-DLINKPY_BYREF_TESTS=ON (with liballocs paths) to enable")
endif()
