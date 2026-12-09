# ---------------------------------------------------------------------------
# Uniqtype mode (LINKPY_UNIQTYPE): a stub library's trampolines are libffi
# closures, typed by __liballocs_get_alloc_type on each stub function, so the
# types come from the liballocs runtime rather than from the auditor's DWARF
# reading. Stub libraries are built by allocscc (linkpy_uq_allocscc).
# ---------------------------------------------------------------------------

if(NOT EXISTS "${LINKPY_LIBALLOCS_DIR}/include/liballocs.h")
    message(FATAL_ERROR "linkpy: LINKPY_UNIQTYPE needs liballocs; no include/liballocs.h "
                        "in LINKPY_LIBALLOCS_DIR=${LINKPY_LIBALLOCS_DIR}")
endif()
if(NOT EXISTS "${LINKPY_ALLOCSCC}")
    message(FATAL_ERROR "linkpy: LINKPY_UNIQTYPE needs allocscc; LINKPY_ALLOCSCC=${LINKPY_ALLOCSCC} not found")
endif()

# The Python host module (_linkpy_uq) calls PyDict_ContainsString and
# PyModule_Add, new in 3.13.
if(PY_VERSION VERSION_LESS 3.13)
    message(FATAL_ERROR "linkpy: LINKPY_UNIQTYPE needs Python 3.13 or later; PYTHON=${PYTHON} is "
                        "${PY_VERSION} (configure a fresh build directory with -DPYTHON=<a 3.13+ interpreter>)")
endif()

find_path(LINKPY_FFI_INCLUDE_DIR ffi.h)
find_library(LINKPY_FFI_LIB NAMES ffi)
if(NOT LINKPY_FFI_INCLUDE_DIR OR NOT LINKPY_FFI_LIB)
    message(FATAL_ERROR "linkpy: LINKPY_UNIQTYPE needs libffi (install libffi-dev)")
endif()
message(STATUS "linkpy: uniqtype mode; liballocs ${LINKPY_LIBALLOCS_DIR}, libffi ${LINKPY_FFI_LIB}")

get_filename_component(_uq_vmext_common "${CMAKE_CURRENT_SOURCE_DIR}/../../vmextensions/common" ABSOLUTE)

# liballocs.h pulls in librunt's and liballocstool's headers (uniqtype-defs.h).
set(LINKPY_UQ_INCLUDE_DIRS
    "${LINKPY_LIBALLOCS_DIR}/include"
    "${LINKPY_LIBALLOCS_DIR}/contrib/libsystrap/contrib/librunt/include"
    "${LINKPY_LIBALLOCS_DIR}/contrib/liballocstool/include"
    "${_uq_vmext_common}"
    "${CMAKE_CURRENT_SOURCE_DIR}")

# -gdwarf-2 -gstrict-dwarf: with DWARF 4/5 a member offset of 64 KiB or more is
# DW_FORM_data4, which liballocs' dwarftypes reads as a location list and drops
# the member. DWARF 2 emits a block. difcsi/libdwarfpp#4 fixes that and is
# pinned; the flags stay until a build without them is verified.
set(LINKPY_UQ_CFLAGS -std=gnu11 -g -O0 -gdwarf-2 -gstrict-dwarf -fPIC)

# The liballocs runtime as the by-reference tests run it. Each test appends
# its own META_BASE=<dir>.
set(LINKPY_UQ_ENV "LD_PRELOAD=${LINKPY_LIBALLOCS_PRELOAD}:${LINKPY_BASETYPES_PROVIDER};LD_LIBRARY_PATH=${LINKPY_LIBALLOCS_DIR}/lib;GLIBC_TUNABLES=glibc.rtld.optional_static_tls=524288")

# uniqtype -> ffi_type, the same mapping the VM extensions' function proxies use.
add_library(linkpy_uq_ffitypes STATIC "${_uq_vmext_common}/ffitypes.c")
target_include_directories(linkpy_uq_ffitypes PRIVATE ${LINKPY_UQ_INCLUDE_DIRS})
# ffitypes.h includes <ffi.h>.
target_include_directories(linkpy_uq_ffitypes PUBLIC "${LINKPY_FFI_INCLUDE_DIR}")
target_link_libraries(linkpy_uq_ffitypes PUBLIC "${LINKPY_FFI_LIB}")
# Hidden, as is the core: each uniqtype runtime links its own copy.
set_target_properties(linkpy_uq_ffitypes PROPERTIES POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)

# linkpy_uq_allocscc(<out> SOURCES <files> [INCLUDE_DIRS <dirs>] [FLAGS <flags>]
#                    [LINK <args>] [DEPENDS <files or targets>] META_BASE <dir>)
#
# Build <out> from SOURCES with allocscc, LINKPY_UQ_CFLAGS and FLAGS, writing its
# -meta.so under META_BASE (the run's META_BASE must name the same directory).
# LINK goes after the sources (-shared, libraries). DEPENDS names what else
# <out> is rebuilt after, such as a CMake-built library LINK names. The caller
# adds a target depending on <out>.
function(linkpy_uq_allocscc out)
    cmake_parse_arguments(ARG "" "META_BASE" "SOURCES;INCLUDE_DIRS;FLAGS;LINK;DEPENDS" ${ARGN})
    if(NOT ARG_SOURCES OR NOT ARG_META_BASE)
        message(FATAL_ERROR "linkpy_uq_allocscc(${out}): SOURCES and META_BASE are required")
    endif()
    list(TRANSFORM ARG_INCLUDE_DIRS PREPEND "-I")
    get_filename_component(out_dir "${out}" DIRECTORY)
    get_filename_component(out_name "${out}" NAME)
    file(MAKE_DIRECTORY "${out_dir}")
    # CIL leaves a cil-*.i.allocs per source in TMPDIR: one of its own per
    # output, under the build directory, removed once the build succeeds.
    set(tmp "${out_dir}/allocscc-tmp-${out_name}")
    add_custom_command(
        OUTPUT "${out}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ARG_META_BASE}" "${tmp}"
        COMMAND ${CMAKE_COMMAND} -E env "LIBALLOCS=${LINKPY_LIBALLOCS_DIR}"
                "LIBALLOCS_OCAML_PREFIX=${LINKPY_OCAML_PREFIX}"
                "META_BASE=${ARG_META_BASE}" "TMPDIR=${tmp}"
                "${LINKPY_ALLOCSCC}" ${LINKPY_UQ_CFLAGS} ${ARG_FLAGS} ${ARG_INCLUDE_DIRS}
                ${ARG_SOURCES} -o "${out}" ${ARG_LINK}
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${tmp}"
        # allocscc leaves its intermediates in the working directory.
        WORKING_DIRECTORY "${out_dir}"
        DEPENDS ${ARG_SOURCES} ${ARG_DEPENDS}
        COMMENT "linkpy uniqtype: building ${out_name} with allocscc"
        VERBATIM)
endfunction()

# The C compiler is the system's and the C++ one g++-16 (top of
# linker/CMakeLists.txt). A C++ link of C objects (ffitypes.c) adds the C
# compiler's runtime directory as -L, ahead of g++-16's, and it holds an older
# libstdc++ that lacks what g++-16's headers call. The C++ driver links the C
# runtime itself. Exported with the variables below, for the tests.
set(CMAKE_C_IMPLICIT_LINK_DIRECTORIES ${CMAKE_CXX_IMPLICIT_LINK_DIRECTORIES})

# The VM-neutral core each callee runtime links: function types from
# liballocs, admissibility, libffi closures in the slots, the registry and
# error C ABI a host module reaches. checkfail.cpp gives the runtimes the
# link-time check's text without linkgen's libdw.
add_library(linkpy_uq_core STATIC uqcore.cpp ../common/checkfail.cpp)
target_include_directories(linkpy_uq_core
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../common"
    PRIVATE ${LINKPY_UQ_INCLUDE_DIRS})
target_compile_definitions(linkpy_uq_core PRIVATE
    LINKPY_LIBALLOCS_PRELOAD="${LINKPY_LIBALLOCS_PRELOAD}")
target_link_libraries(linkpy_uq_core PUBLIC linkpy_uq_ffitypes "${LINKPY_FFI_LIB}" ${CMAKE_DL_LIBS})
# Hidden but for the linkpy_uq_* C ABI (LINKPY_UQ_API): with two uniqtype
# runtimes in a process (a Python and a Lua callee), an exported symbol would
# bind both to the first one's copy and its state.
set_target_properties(linkpy_uq_core PROPERTIES POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# Where the Python host module (_linkpy_uq) is built, for a host's PYTHONPATH,
# and the Lua one (linkpy_uq), for a host's LUA_CPATH.
set(LINKPY_UQ_PYTHON_DIR "${CMAKE_CURRENT_BINARY_DIR}/python")
set(LINKPY_UQ_LUA_DIR "${CMAKE_CURRENT_BINARY_DIR}/lua")

foreach(_v LINKPY_UQ_INCLUDE_DIRS LINKPY_UQ_CFLAGS LINKPY_UQ_ENV LINKPY_UQ_PYTHON_DIR LINKPY_UQ_LUA_DIR
        CMAKE_C_IMPLICIT_LINK_DIRECTORIES)
    set(${_v} "${${_v}}" PARENT_SCOPE)
endforeach()

# --- the Python callee ------------------------------------------------------
# C values <-> Python objects by TypeInfo. No libpython: the runtime links
# it, and a Python host's binding module uses the host's own. Nor
# pycpputils.cpp, whose proxy bridges a pointer takes: whoever links this does.
add_library(linkpy_uq_conv_py STATIC conv_py.cpp)
target_include_directories(linkpy_uq_conv_py PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" ${PY_INCLUDES}
    PRIVATE "${PYCALLOCS_COMMON_DIR}")
target_link_libraries(linkpy_uq_conv_py PUBLIC linkpy_uq_core)
set_target_properties(linkpy_uq_conv_py PROPERTIES POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# The runtime a Python callee's stub library links: linkpy_uq_bind, the VM,
# the handler every closure calls. Embeds the static CPython, as the
# linkstub does. pycheck.cpp and its company are the link-time check's.
add_library(linkpy_uq_py SHARED callee_py.cpp
    ../cpython/pycpputils.cpp ../cpython/pycheck.cpp ../common/linkcheck.cpp
    ../common/linkstub_cache.cpp ../common/linkmap.cpp)
target_include_directories(linkpy_uq_py PRIVATE ../cpython ../common "${PYCALLOCS_COMMON_DIR}"
    ${PY_INCLUDES})
target_compile_definitions(linkpy_uq_py PRIVATE LINKPY_PYTHON_EXE="${LINKPY_PYTHON_EXE}")
target_link_libraries(linkpy_uq_py PRIVATE linkpy_uq_conv_py linkpy_uq_core
    ${PYTHON_LIB} ${PY_SYSLIBS} "${LINKPY_FFI_LIB}")
set_target_properties(linkpy_uq_py PROPERTIES
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
# Its own calls to linkpy_uq_* and the core stay inside it, even when another
# uniqtype runtime (Lua's) is loaded RTLD_GLOBAL and exports the same names.
target_link_options(linkpy_uq_py PRIVATE "LINKER:-Bsymbolic-functions")

# --- the Python host ---------------------------------------------------------
# _linkpy_uq, the extension linkpy.load registers a uniqtype-mode library's
# modules with. No libpython: the host interpreter's API is the one there
# is. The core is for cross_reject: the registry, token and error it uses
# are the callee runtime's, by the library's handle, so its own copies must
# not be exported over the runtime's (host_py.map).
add_library(linkpy_uq_host_py MODULE host_py.cpp uqhost.cpp ../cpython/pycpputils.cpp)
target_include_directories(linkpy_uq_host_py PRIVATE ../cpython "${PYCALLOCS_COMMON_DIR}" ${PY_INCLUDES})
target_link_libraries(linkpy_uq_host_py PRIVATE linkpy_uq_conv_py linkpy_uq_core "${LINKPY_FFI_LIB}"
    ${CMAKE_DL_LIBS})
set_target_properties(linkpy_uq_host_py PROPERTIES
    OUTPUT_NAME _linkpy_uq PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${LINKPY_UQ_PYTHON_DIR}"
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/host_py.map")
target_link_options(linkpy_uq_host_py PRIVATE
    "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/host_py.map")

# --- the Lua callee ---------------------------------------------------------
if(LUA_FOUND)
    # C values <-> Lua values by TypeInfo. Not luacpputils.cpp, whose proxy
    # bridges a pointer takes: whoever links this does.
    add_library(linkpy_uq_conv_lua STATIC conv_lua.cpp)
    target_include_directories(linkpy_uq_conv_lua PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
        PRIVATE ../lua)
    target_link_libraries(linkpy_uq_conv_lua PUBLIC linkpy_uq_core PkgConfig::LUA)
    set_target_properties(linkpy_uq_conv_lua PROPERTIES POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

    # The runtime a Lua callee's stub library links: linkpy_uq_bind, the
    # state, the handler every closure calls. luacheck.cpp and its company
    # are the link-time check's.
    add_library(linkpy_uq_lua SHARED callee_lua.cpp
        ../lua/luacpputils.cpp ../lua/luacheck.cpp ../common/linkcheck.cpp
        ../common/linkstub_cache.cpp ../common/linkmap.cpp)
    target_include_directories(linkpy_uq_lua PRIVATE ../lua ../common)
    target_link_libraries(linkpy_uq_lua PRIVATE linkpy_uq_conv_lua linkpy_uq_core
        PkgConfig::LUA "${LINKPY_FFI_LIB}")
    set_target_properties(linkpy_uq_lua PROPERTIES
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    # As linkpy_uq_py's: its calls stay inside it beside the Python runtime.
    target_link_options(linkpy_uq_lua PRIVATE "LINKER:-Bsymbolic-functions")

    # --- the Lua host ------------------------------------------------------
    # linkpy_uq, the C module linkpy.lua registers a uniqtype-mode library's
    # modules with. No liblua: the host interpreter's is the one there is
    # (lua -Wl,-E, or its shared liblua), so the converter and
    # luacpputils.cpp (the proxy bridges) are compiled in, not
    # linkpy_uq_conv_lua, which links liblua. The core is for cross_reject,
    # as in the Python host (host_lua.map).
    add_library(linkpy_uq_host_lua MODULE host_lua.cpp uqhost.cpp conv_lua.cpp ../lua/luacpputils.cpp)
    target_include_directories(linkpy_uq_host_lua PRIVATE ../lua)
    target_compile_options(linkpy_uq_host_lua PRIVATE ${LUA_CFLAGS})
    target_link_libraries(linkpy_uq_host_lua PRIVATE linkpy_uq_core "${LINKPY_FFI_LIB}" ${CMAKE_DL_LIBS})
    set_target_properties(linkpy_uq_host_lua PROPERTIES
        OUTPUT_NAME linkpy_uq PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${LINKPY_UQ_LUA_DIR}"
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
        LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/host_lua.map")
    target_link_options(linkpy_uq_host_lua PRIVATE
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/host_lua.map")
endif()
