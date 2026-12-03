# reproxy_queries: how many liballocs heap-case queries re-proxying a C object
# makes (allocs.proxy_from_address on an address that already has, or lost, its
# proxy), and what that returns. Run in the by-reference fixture's directory,
# where points.so is, with that fixture's environment minus the auditor (the
# program needs the liballocs preload, not PolyLink).
#
# Not run through tests/run_test.cmake: `cmake -P` aborts under the liballocs
# preload. The script compares its own output with --expect and prints a
# unified diff on a mismatch.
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
