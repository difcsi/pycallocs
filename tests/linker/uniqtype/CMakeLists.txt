# ---------------------------------------------------------------------------
# Uniqtype-mode tests (LINKPY_UNIQTYPE): the libraries whose types are looked
# up are built by allocscc (linkpy_uq_allocscc), and the tests run under the
# liballocs preload (LINKPY_UQ_ENV plus each test's META_BASE).
# ---------------------------------------------------------------------------

# An array inside a struct passed by value (ffitypes.c's COMPOSITE case):
# libffi must see its elements, not a pointer. libsums.so (lib.c) carries the
# functions and their types.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/ffitypes_array")
set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/ffitypes_array")
linkpy_uq_allocscc("${_uq_dir}/libsums.so" SOURCES "${_uq_src}/lib.c"
    LINK -shared META_BASE "${_uq_dir}/meta")
add_custom_target(uq_ffitypes_array_lib ALL DEPENDS "${_uq_dir}/libsums.so")
# main by the plain compiler, as the runtime will be: linked by allocscc,
# ffitypes.o's malloc calls are wrapped too, and liballocs aborts freeing
# their blocks (main has no allocation sites, and the lookup aborts on an
# empty table).
add_executable(uq_ffitypes_array_main "${_uq_src}/main.c")
set_target_properties(uq_ffitypes_array_main PROPERTIES
    OUTPUT_NAME main RUNTIME_OUTPUT_DIRECTORY "${_uq_dir}"
    BUILD_RPATH "${_uq_dir};${LINKPY_LIBALLOCS_DIR}/lib"
    LINK_DEPENDS "${_uq_dir}/libsums.so")
add_dependencies(uq_ffitypes_array_main uq_ffitypes_array_lib)
target_compile_options(uq_ffitypes_array_main PRIVATE -std=gnu11 -g -O0)
target_include_directories(uq_ffitypes_array_main PRIVATE ${LINKPY_UQ_INCLUDE_DIRS})
target_link_libraries(uq_ffitypes_array_main PRIVATE
    "${_uq_dir}/libsums.so" linkpy_uq_ffitypes "${LINKPY_LIBALLOCS_DIR}/lib/liballocs.so")
add_test(NAME uq_ffitypes_array COMMAND $<TARGET_FILE:uq_ffitypes_array_main>)
set_tests_properties(uq_ffitypes_array PROPERTIES
    WORKING_DIRECTORY "${_uq_dir}"
    ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${_uq_dir}/meta"
    # liballocs' own chatter on stderr comes first.
    PASS_REGULAR_EXPRESSION "(^|\n)ok\n")

# The VM-neutral core (linkpy_uq_core) on its own: function types from
# liballocs, a libffi closure in a slot, the error hand-off. libfns.so (lib.c)
# carries the functions; main by the plain compiler, as for ffitypes_array.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/core")
set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/core")
linkpy_uq_allocscc("${_uq_dir}/libfns.so" SOURCES "${_uq_src}/lib.c"
    LINK -shared META_BASE "${_uq_dir}/meta")
add_custom_target(uq_core_lib ALL DEPENDS "${_uq_dir}/libfns.so")
add_executable(uq_core_main "${_uq_src}/main.cpp")
set_target_properties(uq_core_main PROPERTIES
    OUTPUT_NAME main RUNTIME_OUTPUT_DIRECTORY "${_uq_dir}"
    BUILD_RPATH "${_uq_dir};${LINKPY_LIBALLOCS_DIR}/lib"
    LINK_DEPENDS "${_uq_dir}/libfns.so")
add_dependencies(uq_core_main uq_core_lib)
# PIE (g++-16 does not default to it): a non-PIE main's &add is its own PLT
# entry, which liballocs has no type for, not libfns.so's add.
set_target_properties(uq_core_main PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_options(uq_core_main PRIVATE -pie)
target_link_libraries(uq_core_main PRIVATE
    "${_uq_dir}/libfns.so" linkpy_uq_core "${LINKPY_LIBALLOCS_DIR}/lib/liballocs.so")
target_include_directories(uq_core_main PRIVATE ${LINKPY_UQ_INCLUDE_DIRS})
add_test(NAME uq_core COMMAND $<TARGET_FILE:uq_core_main>)
set_tests_properties(uq_core PROPERTIES
    WORKING_DIRECTORY "${_uq_dir}"
    ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${_uq_dir}/meta"
    PASS_REGULAR_EXPRESSION "(^|\n)ok\n"
    # The variadic fallback's: a -meta.so from before is_va was set.
    FAIL_REGULAR_EXPRESSION "variadic only by name")
add_test(NAME uq_core_visibility
    COMMAND sh "${_uq_src}/visibility.sh" $<TARGET_FILE:linkpy_uq_core> $<TARGET_FILE:linkpy_uq_ffitypes>
               $<TARGET_FILE:linkpy_uq_conv_py>)
set_tests_properties(uq_core_visibility PROPERTIES PASS_REGULAR_EXPRESSION "^ok\n$")
# The Python runtime: the C ABI, its language among it, and the static
# CPython's API it embeds, which the interpreter's extension modules bind to.
add_test(NAME uq_py_visibility
    COMMAND sh "${_uq_src}/visibility.sh" -r linkpy_uq_callee_lang -r linkpy_uq_bind_pending_for
               -a "^(_?Py|PY_)"
               $<TARGET_FILE:linkpy_uq_py>)
set_tests_properties(uq_py_visibility PROPERTIES PASS_REGULAR_EXPRESSION "^ok\n$")
# The Python host module: its init function only. The core it links is
# another copy, whose C ABI must not bind in the runtime's place.
add_test(NAME uq_host_py_visibility
    COMMAND sh "${_uq_src}/visibility.sh" -h -a "^PyInit__linkpy_uq$" $<TARGET_FILE:linkpy_uq_host_py>)
set_tests_properties(uq_host_py_visibility PROPERTIES PASS_REGULAR_EXPRESSION "^ok\n$")
# The Lua runtime: the C ABI, its language among it, and Lua's API should it
# embed a static Lua, which the modules it loads bind to.
if(LUA_FOUND)
    add_test(NAME uq_lua_visibility
        COMMAND sh "${_uq_src}/visibility.sh" -r linkpy_uq_callee_lang -r linkpy_uq_bind_pending_for
                -a "^(lua|luaL|luaopen)_"
                $<TARGET_FILE:linkpy_uq_lua> $<TARGET_FILE:linkpy_uq_conv_lua>)
    set_tests_properties(uq_lua_visibility PROPERTIES PASS_REGULAR_EXPRESSION "^ok\n$")
    # The Lua host module: its open function only, and no liblua: the host
    # interpreter's is the one there is.
    add_test(NAME uq_host_lua_visibility
        COMMAND sh "${_uq_src}/visibility.sh" -h -a "^luaopen_linkpy_uq$" -n "^liblua"
                $<TARGET_FILE:linkpy_uq_host_lua>)
    set_tests_properties(uq_host_lua_visibility PROPERTIES PASS_REGULAR_EXPRESSION "^ok\n$")
endif()

# lazy_race: first calls into a dlopen()ed stub library on two threads while
# a third dlopen()s another. As registered both bind as they load, the second
# in its constructor under the loader's lock, with no fallback warning;
# python_uq_lazy_race_lazy below takes the lazy fallback for both.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/lazy_race")
set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/lazy_race")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
_add_linkpy_uq_twin(python_uq_lazy_race NAME python_uq_lazy_race EXT py DLOPEN
    FIXTURE "${_uq_src}" WORK_DIR "${_uq_dir}" INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers})
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/other/*.py.h")
linkpy_uq_stublib(python_uq_lazy_race_other OUTPUT "${_uq_dir}/libother.so" EXT py
    INCLUDE_DIR "${_uq_src}/other" HEADERS ${_uq_headers} META_BASE "${_uq_dir}/meta")
add_dependencies(python_uq_lazy_race_main python_uq_lazy_race_other)
# A deadlock shows as a timeout.
set_tests_properties(python_uq_lazy_race PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "(^|\n)ok\n" FAIL_REGULAR_EXPRESSION "binding at the first call"
    RESOURCE_LOCK uq_lazy_race)
# The same through the lazy fallback (LINKPY_UQ_FORCE_LAZY=1), which warns
# once per library: the first calls bind libinit.so while libother.so's
# constructor defers under the loader's lock.
add_test(NAME python_uq_lazy_race_lazy COMMAND python_uq_lazy_race_main)
set_tests_properties(python_uq_lazy_race_lazy PROPERTIES TIMEOUT 60 RESOURCE_LOCK uq_lazy_race
    WORKING_DIRECTORY "${_uq_dir}"
    ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${_uq_dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;LINKPY_UQ_FORCE_LAZY=1"
    PASS_REGULAR_EXPRESSION "linkpy: WARNING: libinit\\.so: binding at the first call, not at load: LINKPY_UQ_FORCE_LAZY=1 .*linkpy: WARNING: libother\\.so: binding at the first call.*(^|\n)ok\n")

# bind_race: linkpy_uq_bind_pending and linkpy_uq_refuse called over and
# over on two threads while main dlopen()s a stub library, which binds in its
# constructor under the loader's lock (lazy_race's modules). A deadlock shows
# as a timeout.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/bind_race")
set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/bind_race")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lazy_race/include/*.py.h")
_add_linkpy_uq_twin(python_uq_bind_race NAME python_uq_bind_race EXT py DLOPEN
    FIXTURE "${_uq_src}" WORK_DIR "${_uq_dir}" INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lazy_race/include"
    HEADERS ${_uq_headers})
file(GLOB _uq_headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lazy_race/other/*.py.h")
linkpy_uq_stublib(python_uq_bind_race_other OUTPUT "${_uq_dir}/libother.so" EXT py
    INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lazy_race/other" HEADERS ${_uq_headers} META_BASE "${_uq_dir}/meta")
add_dependencies(python_uq_bind_race_main python_uq_bind_race_other)
set_tests_properties(python_uq_bind_race PROPERTIES TIMEOUT 60
    PASS_REGULAR_EXPRESSION "(^|\n)sub: 2\nok\n")

# bind_pending: a dlopen()ed stub library with a function LinkPy cannot
# marshal; linkpy_uq_bind_pending reports it rather than a first call aborting.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/bind_pending")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
_add_linkpy_uq_twin(python_uq_bind_pending NAME python_uq_bind_pending EXT py DLOPEN
    FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/bind_pending"
    INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers})
set_tests_properties(python_uq_bind_pending PROPERTIES PASS_REGULAR_EXPRESSION "(^|\n)ok\n"
    RESOURCE_LOCK uq_bind_pending)
# bind_at_load: the same library, bound as it loads, as liballocs types it in
# its constructor: the dlopen returns rather than exit, with no fallback
# warning, bind_pending reports the refusal, and a call into it then aborts
# with the same error.
# bind_lazy: the same through the lazy fallback (LINKPY_UQ_FORCE_LAZY=1),
# which warns: the thunks bind at bind_pending, and fail the call.
foreach(_mode at_load lazy)
    set(_env "${LINKPY_UQ_ENV};META_BASE=${CMAKE_CURRENT_BINARY_DIR}/bind_pending/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq")
    set(_bound "at load")
    if(_mode STREQUAL lazy)
        string(APPEND _env ";LINKPY_UQ_FORCE_LAZY=1")
        set(_bound "lazily")
    endif()
    add_test(NAME python_uq_bind_${_mode}
        COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/check_bind_at_load.sh" ${_mode}
                $<TARGET_FILE:python_uq_bind_pending_main>)
    set_tests_properties(python_uq_bind_${_mode} PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bind_pending" ENVIRONMENT "${_env}"
        PASS_REGULAR_EXPRESSION "(^|\n)bound ${_bound}\n" RESOURCE_LOCK uq_bind_pending)
endforeach()

# bind_pending_check: a dlopen()ed stub library whose module lacks a
# function; linkpy_uq_bind_pending returns the link-time check's report.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/bind_pending_check")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
_add_linkpy_uq_twin(python_uq_bind_pending_check NAME python_uq_bind_pending_check EXT py DLOPEN
    FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/bind_pending_check"
    INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers})
# Both bind_pending_check tests run in its directory: one at a time.
set_tests_properties(python_uq_bind_pending_check PROPERTIES PASS_REGULAR_EXPRESSION "(^|\n)ok\n"
    RESOURCE_LOCK uq_bind_pending_check)
# The same, with an interpreter the check cannot run: the report says the
# check did not finish.
add_test(NAME python_uq_bind_pending_unfinished
    COMMAND python_uq_bind_pending_check_main unfinished)
set_tests_properties(python_uq_bind_pending_unfinished PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bind_pending_check"
    ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${CMAKE_CURRENT_BINARY_DIR}/bind_pending_check/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;LINKPY_CHECK_CACHE=0;LINKPY_PYTHON=/nonexistent/python"
    PASS_REGULAR_EXPRESSION "(^|\n)ok\n" RESOURCE_LOCK uq_bind_pending_check)

# reject_float_array: a by-value struct holding an array other than char[N]
# refuses the load, naming the function and the array's type.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/reject_float_array")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
_add_linkpy_uq_twin(python_uq_reject_float_array NAME python_uq_reject_float_array EXT py
    FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/reject_float_array"
    INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers}
    REFUSED "linkpy: ERROR: .*sum_f2: .*array of float")

# reject_pointer_member: a by-value struct holding a pointer other than
# char * refuses the load, naming the function, the member and the struct.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/reject_pointer_member")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
_add_linkpy_uq_twin(python_uq_reject_pointer_member NAME python_uq_reject_pointer_member EXT py
    FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/reject_pointer_member"
    INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers}
    REFUSED "linkpy: ERROR: ptrs\\.deref: .*pointer member p of struct holder")

# reject_nested_pointer_member: the same, one struct down: the nested
# struct's refusal names the member that holds it.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/reject_nested_pointer_member")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
_add_linkpy_uq_twin(python_uq_reject_nested_pointer_member NAME python_uq_reject_nested_pointer_member EXT py
    FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/reject_nested_pointer_member"
    INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers}
    REFUSED "linkpy: ERROR: ptrs\\.deref_outer: .*pointer member p of struct holder \\(member h of struct outer\\)")

# raise: a Python function that raises, and results that do not convert (not
# an int, past the 64-bit range, negative for an unsigned), called from C:
# each prints its traceback and aborts, naming the function. lua_uq_raise is
# its Lua mirror.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/raise")
set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/raise")
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
_add_linkpy_uq_twin(python_uq_raise NAME python_uq_raise EXT py
    FIXTURE "${_uq_src}" WORK_DIR "${_uq_dir}" INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers}
    CHECK "${_uq_src}/check.sh")

# py_host_py: a Python host refuses a uniqtype-mode Python stub library, whose
# runtime embeds a second CPython, before making it global (its constructor
# has bound it, but no VM starts); a call from C into it then aborts (in a
# child), refused by its handler.
set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/py_host_py")
set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/py_host_py")
file(MAKE_DIRECTORY "${_uq_dir}")
file(CREATE_LINK "${_uq_src}/src" "${_uq_dir}/src" SYMBOLIC)
file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.py.h")
linkpy_uq_stublib(python_uq_py_host_py_init OUTPUT "${_uq_dir}/libinit.so" EXT py
    INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers} META_BASE "${_uq_dir}/meta")
add_test(NAME python_uq_py_host_py COMMAND "${PYTHON}" "${_uq_src}/src/app.py")
set_tests_properties(python_uq_py_host_py PROPERTIES
    WORKING_DIRECTORY "${_uq_dir}"
    ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${_uq_dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;PYTHONPATH=${LINKPY_ROOT}/cpython:${LINKPY_UQ_PYTHON_DIR}"
    PASS_REGULAR_EXPRESSION "ImportError: linkpy: ERROR: [^\n]*libinit\\.so: the host language matches the callee language \\(python\\). a same-language stub library would alias two interpreters in one process\nnot global\n.*linkpy: ERROR: mytest\\.twice: the Python host refused its stub library: the host language matches the callee language \\(python\\)\n.*call refused\n")

# no_preload_host: a VM host's linkpy.load of a uniqtype-mode library without
# the liballocs preload raises the refusal, naming the fix, and the
# interpreter goes on, rather than the library's constructor exiting it. The
# Python host over py_host_py's library (refused before its language is
# looked at), the Lua host over reregister_lua's below.
set(_uq_np "${CMAKE_CURRENT_SOURCE_DIR}/no_preload")
set(_uq_np_env "${LINKPY_UQ_ENV}")
list(FILTER _uq_np_env EXCLUDE REGEX "^LD_PRELOAD=")
set(_uq_np_regex "refused: linkpy: ERROR: [^\n]*libinit\\.so: no liballocs type for its functions; run with LD_PRELOAD=[^\n]*\nstill running\n")
add_test(NAME python_uq_no_preload_host COMMAND "${PYTHON}" "${_uq_np}/app.py" mytest)
set_tests_properties(python_uq_no_preload_host PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/py_host_py"
    ENVIRONMENT "${_uq_np_env};META_BASE=${CMAKE_CURRENT_BINARY_DIR}/py_host_py/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;PYTHONPATH=${LINKPY_ROOT}/cpython:${LINKPY_UQ_PYTHON_DIR}"
    PASS_REGULAR_EXPRESSION "${_uq_np_regex}")

# reregister: a host registers a uniqtype-mode library it refuses (a union
# parameter) twice, and is refused the same way both times
# (linkpy_uq_bind_pending_for). A Python host over a Lua library here; the
# Lua host over a Python one below.
set(_uq_rr "${CMAKE_CURRENT_SOURCE_DIR}/reregister")
set(_uq_rr_regex "refused: linkpy: ERROR: badunion\\.takes_union: parameter 1: union Number[^\n]*\nrefused again\n")
if(LUA_FOUND)
    set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/reregister_py")
    file(MAKE_DIRECTORY "${_uq_dir}")
    file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_rr}/include_lua/*.lua.h")
    linkpy_uq_stublib(python_uq_reregister_init OUTPUT "${_uq_dir}/libinit.so" EXT lua
        INCLUDE_DIR "${_uq_rr}/include_lua" HEADERS ${_uq_headers} META_BASE "${_uq_dir}/meta")
    add_test(NAME python_uq_reregister COMMAND "${PYTHON}" "${_uq_rr}/src/app.py")
    set_tests_properties(python_uq_reregister PROPERTIES
        WORKING_DIRECTORY "${_uq_dir}"
        ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${_uq_dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;PYTHONPATH=${LINKPY_UQ_PYTHON_DIR}"
        PASS_REGULAR_EXPRESSION "${_uq_rr_regex}")
endif()

# lua_uq_raise: a Lua function that raises, and results that do not convert
# (not an integer, past the 64-bit range, negative for an unsigned), called
# from C: each prints what failed and aborts, naming the function.
if(LUA_FOUND)
    set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/raise_lua")
    file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.lua.h")
    _add_linkpy_uq_twin(lua_uq_raise NAME lua_uq_raise EXT lua
        FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/raise_lua"
        INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers} CHECK "${_uq_src}/check.sh")

    # lua_uq_bind_pending_check: bind_pending_check's main against a Lua
    # module that lacks a function.
    set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/bind_pending_check_lua")
    file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.lua.h")
    _add_linkpy_uq_twin(lua_uq_bind_pending_check NAME lua_uq_bind_pending_check EXT lua DLOPEN
        FIXTURE "${_uq_src}" WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/bind_pending_check_lua"
        INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers})
    set_tests_properties(lua_uq_bind_pending_check PROPERTIES PASS_REGULAR_EXPRESSION "(^|\n)ok\n")

    # reregister, the Lua host's.
    set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/reregister_lua")
    file(MAKE_DIRECTORY "${_uq_dir}")
    file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_rr}/include_py/*.py.h")
    linkpy_uq_stublib(lua_uq_reregister_init OUTPUT "${_uq_dir}/libinit.so" EXT py
        INCLUDE_DIR "${_uq_rr}/include_py" HEADERS ${_uq_headers} META_BASE "${_uq_dir}/meta")
    add_dependencies(lua_uq_reregister_init linkpy_uq_host_lua)
    add_test(NAME lua_uq_reregister COMMAND "${LINKPY_LUA_INTERP}" "${_uq_rr}/src/app.lua")
    set_tests_properties(lua_uq_reregister PROPERTIES
        WORKING_DIRECTORY "${_uq_dir}"
        ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${_uq_dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;LUA_CPATH=${LINKPY_UQ_LUA_DIR}/?.so"
        PASS_REGULAR_EXPRESSION "${_uq_rr_regex}")

    # no_preload_host, the Lua host's (above).
    add_test(NAME lua_uq_no_preload_host COMMAND "${LINKPY_LUA_INTERP}" "${_uq_np}/app.lua" badunion)
    set_tests_properties(lua_uq_no_preload_host PROPERTIES
        WORKING_DIRECTORY "${_uq_dir}"
        ENVIRONMENT "${_uq_np_env};META_BASE=${_uq_dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;LUA_PATH=${LINKPY_ROOT}/lua/?.lua;LUA_CPATH=${LINKPY_UQ_LUA_DIR}/?.so"
        PASS_REGULAR_EXPRESSION "${_uq_np_regex}")

    # lua_host_lua: a Lua host refuses a uniqtype-mode Lua stub library, as
    # the Python host a Python one, before making it global, and again on the
    # next load; a call from C into it then aborts (in a child, through
    # luaproxy).
    set(_uq_src "${CMAKE_CURRENT_SOURCE_DIR}/lua_host_lua")
    set(_uq_dir "${CMAKE_CURRENT_BINARY_DIR}/lua_host_lua")
    file(MAKE_DIRECTORY "${_uq_dir}")
    file(CREATE_LINK "${_uq_src}/src" "${_uq_dir}/src" SYMBOLIC)
    file(GLOB _uq_headers CONFIGURE_DEPENDS "${_uq_src}/include/*.lua.h")
    linkpy_uq_stublib(lua_uq_lua_host_lua_init OUTPUT "${_uq_dir}/libinit.so" EXT lua
        INCLUDE_DIR "${_uq_src}/include" HEADERS ${_uq_headers} META_BASE "${_uq_dir}/meta")
    add_dependencies(lua_uq_lua_host_lua_init linkpy_uq_host_lua)
    add_test(NAME lua_uq_lua_host_lua COMMAND "${LINKPY_LUA_INTERP}" "${_uq_src}/src/app.lua")
    set_tests_properties(lua_uq_lua_host_lua PROPERTIES
        WORKING_DIRECTORY "${_uq_dir}"
        ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${_uq_dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;LUA_PATH=${LINKPY_ROOT}/lua/?.lua;LUA_CPATH=${LINKPY_UQ_LUA_DIR}/?.so\\;${LINKPY_LUAPROXY_DIR}/?.so"
        PASS_REGULAR_EXPRESSION "refused: linkpy: ERROR: [^\n]*libinit\\.so: the host language matches the callee language \\(lua\\). a same-language stub library would alias two interpreters in one process\nrefused again\nnot global\n.*linkpy: ERROR: mytest\\.twice: the Lua host refused its stub library: the host language matches the callee language \\(lua\\)\n.*call refused\n")
endif()
