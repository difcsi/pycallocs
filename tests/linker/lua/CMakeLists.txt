# Lua test suite. Mirror image of ../cpython/: the same value tests and
# typecheck tests, registered through the same helpers (add_linkpy_test /
# add_linkpy_typecheck_tests defined in ../tests.cmake) with LANG lua. Only
# wired when liblua was found (guarded in linker/CMakeLists.txt).
#
# Each value test runs a C main, linked against a Lua stub library, that calls Lua
# functions through the JIT-compiled liblinkstub.so under LD_AUDIT=audit_lua.so:
#   lua_simple_divide — scalar args + number return.
#   lua_struct        — by-value struct RETURN (table -> struct, reflection).
#   lua_struct_arg    — by-value struct ARGUMENT (struct -> table, reflection).
#   lua_generated_header — header derived from ---@ hints by luahgen (no
#                          hand-written .lua.h): the full Lua pipeline end to end.

add_linkpy_test(simple_divide LANG lua PRELINK UNIQTYPE)
# dlopen_divide: the Lua mirror of the Python dlopen test -- resolves divide() at
# runtime via dlopen + dlsym instead of load-time linking (see ../cpython).
add_linkpy_test(dlopen_divide LANG lua DLOPEN UNIQTYPE)
add_linkpy_test(struct LANG lua UNIQTYPE)
add_linkpy_test(struct_arg LANG lua PRELINK UNIQTYPE)
# prelink_same_source: the auditor's cached linkstub.cpp and linkpygen's are
# byte-identical (see ../cpython/check_prelink_same_source.sh).
get_test_property(lua_struct_arg ENVIRONMENT _struct_arg_env)
add_test(NAME lua_prelink_same_source
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/../cpython/check_prelink_same_source.sh"
            $<TARGET_FILE:linkpygen> $<TARGET_FILE:lua_struct_arg_main> lua)
set_tests_properties(lua_prelink_same_source PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/struct_arg"
    ENVIRONMENT "${_struct_arg_env}")
add_linkpy_test(generated_header LANG lua GENERATE_HEADERS UNIQTYPE)

# missing_function: a stub whose Lua function does not exist refuses the load,
# whether the init library is a start-up dependency or dlopen()ed (as
# python_missing_function*). The check runs while the program starts, where it
# must not throw (glibc bug 30515).
foreach(_fixture simple_divide dlopen_divide)
    if(_fixture STREQUAL simple_divide)
        set(_t lua_missing_function)
    else()
        set(_t lua_missing_function_dlopen)
    endif()
    get_test_property(lua_${_fixture} ENVIRONMENT _fixture_env)
    add_test(NAME ${_t}
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_missing_function.sh"
                $<TARGET_FILE:lua_${_fixture}_main>)
    set_tests_properties(${_t} PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_fixture}"
        ENVIRONMENT "${_fixture_env}")
endforeach()
# prelink_missing_function: linkpygen checks the Lua functions as the auditor
# does, unless --no-check.
linkstub_build_cmd(_simple_divide_cmd CALLEE lua
    INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/simple_divide/include")
# LUA_VERSUFFIX: Lua reads LUA_PATH_<major>_<minor> before LUA_PATH.
string(REGEX REPLACE "^([0-9]+)\\.([0-9]+).*" "_\\1_\\2" _lua_versuffix "${LUA_VERSION}")
add_test(NAME lua_prelink_missing_function
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_prelink_missing_function.sh"
            $<TARGET_FILE:linkpygen> $<TARGET_FILE:lua_simple_divide_init>
            "${LINKPY_LUA_TEMPLATE}" "${_simple_divide_cmd}" "${_lua_versuffix}")
set_tests_properties(lua_prelink_missing_function PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide")

# missing_function_warm: the check runs on a linkstub cache hit too.
get_test_property(lua_simple_divide ENVIRONMENT _simple_divide_env)
add_test(NAME lua_missing_function_warm
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_missing_function_warm.sh"
            $<TARGET_FILE:lua_simple_divide_main>)
set_tests_properties(lua_missing_function_warm PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")

# environ_moved: the host moves its environment to the heap and overwrites the
# original strings before loading the init library; the module is reachable
# only through LUA_PATH, which the auditor's check takes from its start-up
# snapshot (see ../cpython).
add_linkpy_test(environ_moved LANG lua DLOPEN)
set_property(TEST lua_environ_moved APPEND PROPERTY ENVIRONMENT
    "LUA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/environ_moved/elsewhere/?.lua;;")

# check_cache: a start whose check is recorded and unchanged runs no module
# code in the auditor; a shadowing module invalidates the record.
add_test(NAME lua_check_cache
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_check_cache.sh"
            $<TARGET_FILE:lua_simple_divide_main>)
set_tests_properties(lua_check_cache PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_simple_divide_env}")

# rebind: each call sees the module as it is at that moment -- a function
# reassigned in the module's table and a module replaced in package.loaded --
# so the function may not be kept across calls (see ../cpython).
add_linkpy_test(rebind LANG lua UNIQTYPE)

# init_lib_dir: the Lua module sits next to libinit.so (copied there at
# configure time), with no LUA_PATH pointing at it, and the program runs from
# another directory (./?.lua would find it otherwise): the init library's
# directory must be on the module search path, the prelinked linkstub's too
# (see ../cpython).
add_linkpy_test(init_lib_dir LANG lua PRELINK UNIQTYPE)
foreach(_t init_lib_dir init_lib_dir_prelinked)
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/init_lib_dir/beside/beside.lua"
         DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/${_t}")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_t}/elsewhere")
    set_tests_properties(lua_${_t} PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_t}/elsewhere")
endforeach()

# env_after_load: the host sets LUA_PATH only after loading the init library,
# so the linkstub's state must start at the first call, not at load time (the
# module is only reachable through that LUA_PATH; see ../cpython). Nothing is
# reachable at load time, so the link-time check is off.
add_linkpy_test(env_after_load LANG lua DLOPEN UNIQTYPE)
set_property(TEST lua_env_after_load APPEND PROPERTY ENVIRONMENT
    "LATE_MODULE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/env_after_load/elsewhere" "LINKPY_CHECK=0")

# Benchmarks, as ../cpython's, with the same mains: bench_divide is the fixed
# cost of one trampoline call; bench_structs (uniqtype only, below) the
# by-value structs carrying fixed-capacity arrays in both directions, and a
# flat struct of strings. See them with `ctest -R lua_bench -V`;
# LINKPY_BENCH_CALLS sets the iteration count.
add_linkpy_test(bench_divide LANG lua UNIQTYPE)

add_linkpy_typecheck_tests(LANG lua)

# linkstub_pch: the JIT compile loads the Lua flavour's precompiled header
# (see python_linkstub_pch).
get_test_property(lua_simple_divide ENVIRONMENT _lua_simple_divide_env)
add_test(NAME lua_linkstub_pch
    COMMAND sh "${LINKPY_TESTS_DIR}/check_linkstub_pch.sh" $<TARGET_FILE:lua_simple_divide_main>)
set_tests_properties(lua_linkstub_pch PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/simple_divide"
    ENVIRONMENT "${_lua_simple_divide_env}")

# ---------------------------------------------------------------------------
# By-reference (ptr_arg) test: bump(struct Point *) -- Lua adds 100 to p.x
# through a luaproxy proxy; main asserts the write is visible back in C. Needs
# the liballocs runtime + luaproxy.so, so OFF by default (mirror of the Python
# byref test; enable both with -DLINKPY_BYREF_TESTS=ON).
# ---------------------------------------------------------------------------
if(LINKPY_BYREF_TESTS)
    add_linkpy_byref_test(ptr_arg LANG lua UNIQTYPE)
else()
    message(STATUS "linkpy: Lua by-reference (ptr_arg) test disabled; "
                   "-DLINKPY_BYREF_TESTS=ON (with liballocs paths) to enable")
endif()

# call_native: the call a Lua-host binding makes into native code goes through
# the hosting Lua's native-call transition when it exports one
# (lua_callnative), and is direct otherwise; result and exceptions reach the
# caller the same either way. The program stands in for the host: one build
# exports a counting transition, the other none. (The Python-host twin is
# python_call_native_*.)
foreach(_variant with_transition direct)
    set(_t lua_call_native_${_variant})
    add_executable(${_t} call_native/main.cpp)
    target_include_directories(${_t} PRIVATE "${LINKPY_ROOT}/lua" ${LUA_INCLUDE_DIRS})
    target_link_libraries(${_t} PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(${_t} PROPERTIES ENABLE_EXPORTS ON)   # dlsym finds the stand-in
    add_test(NAME ${_t} COMMAND ${_t})
endforeach()
target_compile_definitions(lua_call_native_direct PRIVATE NO_TRANSITION)

if(LINKPY_UNIQTYPE)
    # uq_no_preload: without the liballocs preload no stub function has a
    # type, so the uniqtype libinit.so refuses to load (see ../cpython).
    get_test_property(lua_simple_divide_uniqtype ENVIRONMENT _uq_env)
    list(FILTER _uq_env EXCLUDE REGEX "^LD_PRELOAD=")
    add_test(NAME lua_uq_no_preload
        COMMAND sh "${LINKPY_TESTS_DIR}/uniqtype/check_refused.sh"
                "^linkpy: ERROR: [a-z]+\\.[a-z]+: no liballocs type for this function; run with LD_PRELOAD="
                $<TARGET_FILE:lua_simple_divide_uniqtype_main>)
    set_tests_properties(lua_uq_no_preload PROPERTIES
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
            set(_t lua_uq_missing_function)
            set(_fixture simple_divide)
        elseif(_mode STREQUAL first_call)
            set(_t lua_uq_missing_function_dlopen)
        else()
            set(_t lua_uq_missing_function_lazy)
        endif()
        get_test_property(lua_${_fixture}_uniqtype ENVIRONMENT _fixture_env)
        if(_mode STREQUAL lazy)
            list(APPEND _fixture_env LINKPY_UQ_FORCE_LAZY=1)
        endif()
        add_test(NAME ${_t}
            COMMAND sh "${LINKPY_TESTS_DIR}/uniqtype/check_missing_function_uq.sh" lua ${_mode}
                    $<TARGET_FILE:lua_${_fixture}_uniqtype_main>)
        set_tests_properties(${_t} PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${_fixture}_uniqtype"
            ENVIRONMENT "${_fixture_env}")
    endforeach()

    # bench_structs has no JIT twin: the Lua marshallers (luacpputils.hpp)
    # take no array members, nor char * ones into Lua, and its linkstub does
    # not compile.
    set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/bench_structs")
    file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.lua.h")
    _add_linkpy_uq_twin(lua_bench_structs NAME lua_bench_structs_uniqtype EXT lua
        FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/bench_structs_uniqtype"
        INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers})

    # The twins' share of their plain tests' set-up above.
    set_property(TEST lua_env_after_load_uniqtype APPEND PROPERTY ENVIRONMENT
        "LATE_MODULE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/env_after_load/elsewhere" "LINKPY_CHECK=0")
    # Its dlopen("libinit.so") is the auditor's to redirect in the plain test.
    # Not main's rpath: liballocs' dlopen wrapper is the caller the loader sees.
    set_property(TEST lua_env_after_load_uniqtype APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "LD_LIBRARY_PATH=path_list_append:${CMAKE_CURRENT_BINARY_DIR}/env_after_load_uniqtype")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/init_lib_dir/beside/beside.lua"
         DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/init_lib_dir_uniqtype")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/init_lib_dir_uniqtype/elsewhere")
    set_tests_properties(lua_init_lib_dir_uniqtype PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/init_lib_dir_uniqtype/elsewhere")
endif()
