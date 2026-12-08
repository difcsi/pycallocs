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
