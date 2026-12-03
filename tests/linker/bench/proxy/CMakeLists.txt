# reproxy_queries: how many liballocs heap-case queries re-proxying a C object
# makes (allocs.proxy_from_address on an address that already has, or lost, its
# proxy), and what that returns. Run in the by-reference fixture's directory,
# where points.so is, with that fixture's environment minus the auditor (the
# program needs the liballocs preload, not PolyLink).
#
# Not run through tests/run_test.cmake: `cmake -P` aborts under the liballocs
# preload. The script compares its own output with --expect and prints a
# unified diff on a mismatch.
if(CMAKE_VERSION VERSION_LESS 3.28)
    message(STATUS "cross_reproxy_queries skipped: get_test_property(DIRECTORY) needs CMake >= 3.28")
else()
get_test_property(cross_bench_lua_py_ref ENVIRONMENT DIRECTORY "${LINKPY_TESTS_DIR}/cross" _reproxy_env)
get_test_property(cross_bench_lua_py_ref WORKING_DIRECTORY DIRECTORY "${LINKPY_TESTS_DIR}/cross" _reproxy_workdir)
list(FILTER _reproxy_env EXCLUDE REGEX "^LD_AUDIT=")
list(APPEND _reproxy_env "PYTHONPATH=${LINKPY_ALLOCS_PYTHONPATH}")
add_test(NAME cross_reproxy_queries
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/reproxy_queries.py"
            --expect "${CMAKE_CURRENT_SOURCE_DIR}/reproxy_queries.out")
set_tests_properties(cross_reproxy_queries PROPERTIES
    WORKING_DIRECTORY "${_reproxy_workdir}"
    ENVIRONMENT "${_reproxy_env}")
endif()

# Tools of proxy_bench.py (what a proxy's life costs, counted in-process; see
# tests/linker/bench/README.md). Built into <build>/bench/proxy/:
#   pcount_py.so   user-mode instruction/cycle counters, C API for ctypes
#   pcount.so      the same as a Lua module (luaopen_pcount; stock Lua headers)
#   ptrprobe.so    Lua module: linkpy::lua::ptr_from_proxy, step by step
#   qcost.so       cost of one liballocs query, from C (ctypes)
#   bintree.so     tests/libs/bintree/bintree.c with plain allocscc, the raw
#                  (untransformed) tree proxy_bench.py walks
set(_pb_dir "${CMAKE_BINARY_DIR}/bench/proxy")
function(add_proxy_bench_module target name)
    add_library(${target} MODULE ${ARGN})
    set_target_properties(${target} PROPERTIES
        PREFIX "" OUTPUT_NAME "${name}" LIBRARY_OUTPUT_DIRECTORY "${_pb_dir}")
    target_compile_options(${target} PRIVATE -O2 -g)
endfunction()
add_proxy_bench_module(bench_proxy_pcount_py pcount_py "${CMAKE_CURRENT_SOURCE_DIR}/pcount.c")
add_proxy_bench_module(bench_proxy_qcost qcost "${CMAKE_CURRENT_SOURCE_DIR}/qcost.c")
set(_pb_outputs bench_proxy_pcount_py bench_proxy_qcost)
if(LUA_FOUND)
    add_proxy_bench_module(bench_proxy_pcount pcount "${CMAKE_CURRENT_SOURCE_DIR}/pcount.c")
    target_compile_definitions(bench_proxy_pcount PRIVATE WITH_LUA)
    add_proxy_bench_module(bench_proxy_ptrprobe ptrprobe "${CMAKE_CURRENT_SOURCE_DIR}/ptrprobe.c")
    foreach(t bench_proxy_pcount bench_proxy_ptrprobe)
        target_include_directories(${t} PRIVATE ${LUA_INCLUDE_DIRS})
    endforeach()
    list(APPEND _pb_outputs bench_proxy_pcount bench_proxy_ptrprobe)
endif()

# bintree.so: the clib recipe of add_linkpy_cross_test(... BYREF).
set(_pb_bintree "${_pb_dir}/bintree.so")
add_custom_command(
    OUTPUT "${_pb_bintree}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_pb_dir}/meta"
    COMMAND ${CMAKE_COMMAND} -E env "LIBALLOCS=${LINKPY_LIBALLOCS_DIR}"
            "LIBALLOCS_OCAML_PREFIX=${LINKPY_OCAML_PREFIX}"
            "META_BASE=${_pb_dir}/meta"
            "${LINKPY_ALLOCSCC}" -std=gnu11 -g -fPIC -shared
            "${PYCALLOCS_ROOT}/tests/libs/bintree/bintree.c" -o "${_pb_bintree}"
    DEPENDS "${PYCALLOCS_ROOT}/tests/libs/bintree/bintree.c"
    COMMENT "proxy bench: building bintree.so with allocscc"
    VERBATIM)
add_custom_target(bench_proxy_bintree DEPENDS "${_pb_bintree}")
add_custom_target(bench_proxy_tools DEPENDS ${_pb_outputs} bench_proxy_bintree)
