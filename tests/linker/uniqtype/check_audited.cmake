# A uniqtype-mode program run under the auditor loads its libinit.so as
# itself: it prints what it does without the auditor, and the fresh linkstub
# cache directory stays empty (the auditor compiled nothing). The library's
# own link-time check still runs, but keeps no record there.
#
# Invoked via `cmake -P`. Inputs (via -D):
#   MAIN    the program
#   CACHE   a directory for LINKPY_CACHE_DIR, emptied first
#   EXPECT  a regex its stdout matches

file(REMOVE_RECURSE "${CACHE}")
file(MAKE_DIRECTORY "${CACHE}")
set(ENV{LINKPY_CACHE_DIR} "${CACHE}")
set(ENV{LINKPY_CHECK_CACHE} 0)
execute_process(COMMAND "${MAIN}" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
message(STATUS "stdout:\n${out}stderr:\n${err}")
file(GLOB_RECURSE cached LIST_DIRECTORIES true "${CACHE}/*")
file(REMOVE_RECURSE "${CACHE}")
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${MAIN} exited ${rc}")
endif()
if(NOT out MATCHES "${EXPECT}")
    message(FATAL_ERROR "stdout does not match: ${EXPECT}")
endif()
if(cached)
    message(FATAL_ERROR "the auditor wrote to the linkstub cache: ${cached}")
endif()
message(STATUS "loaded as itself, cache empty")
