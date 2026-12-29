# ---------------------------------------------------------------------------
# linkpy test helpers, include()d from linker/CMakeLists.txt. The suite is
# mirrored across two languages: tests/linker/cpython/ and tests/linker/lua/
# hold the *same* set of fixtures (simple_divide, struct, struct_arg,
# generated_header, typecheck/{good,bad}), and register the *same* tests through
# the language-parameterized helpers defined here. Only the language seams differ
# (source extension, stub-header suffix, header generator, marshalling library,
# VM template, and the LD_AUDIT auditor). Registered test names are prefixed with
# the language: python_simple_divide, lua_simple_divide, ...
#
# Each fixture directory holds:
#   include/*.<lang>.h   stub headers fed to pystubgen (omitted with GENERATE_HEADERS)
#   src/*.<lang>         scripting sources
#   src/main.c           driver that links the generated init library
#
# Both languages carry a by-reference (ptr_arg) test -- pointer arguments
# escape into the VM via a proxy (pycallocs for Python, luaproxy for Lua) and
# writes propagate back to C; they need the liballocs runtime and are gated
# behind LINKPY_BYREF_TESTS. The heap-hints tests remain Python-only.
#
# Paths are anchored on LINKPY_ROOT / LINKPY_TESTS_DIR (set by the includer),
# not CMAKE_SOURCE_DIR: the latter points at the superproject when the linker
# tree is consumed via add_subdirectory.
# ---------------------------------------------------------------------------

# Compiled linkstubs are cached by content hash (linkstub_cache.cpp); the tests
# keep theirs in the build tree rather than the user's ~/.cache.
set(LINKPY_TEMPLATE "${LINKPY_ROOT}/cpython/template.cpp")
set(LINKPY_LUA_TEMPLATE "${LINKPY_ROOT}/lua/template_lua.cpp")

# Shared, language-agnostic lmap-mode check (driven with -DTOOL/-DSRC).
set(LINKPY_LMAP_CHECK "${LINKPY_TESTS_DIR}/check_typecheck_lmap.cmake")

# ---------------------------------------------------------------------------
# add_linkpy_test(<name> LANG <python|lua> [GENERATE_HEADERS] [DLOPEN] [PRELINK])
#
# Build a stub library from <name>/include/*.<lang>.h (or, with GENERATE_HEADERS,
# derive the headers from the sources' type hints via the language's *hgen tool),
# build <name>/src/main.c against it, and register a ctest that runs main under
# the language's LD_AUDIT auditor so the JIT-compiled trampolines marshal C<->VM.
# The body is identical for both languages; only the seams set below differ.
#
# With DLOPEN, main does not link the init library at load time; it resolves the
# foreign functions at runtime with dlopen("libinit.so") + dlsym, which the
# auditor redirects to liblinkstub.so the same way it redirects a load-time
# dependency. Used by the dlopen_* fixtures to cover the runtime-loading path.
#
# With PRELINK, also <lang>_<name>_prelinked: the same main against the
# linkstub linkpygen built ahead of time (linkpy_prelink), run without the
# auditor. The stub library would abort if called, so a pass is the prelinked
# library's.
#
# With UNIQTYPE (and LINKPY_UNIQTYPE on), also <lang>_<name>_uniqtype: the same
# main against a uniqtype-mode libinit.so (_add_linkpy_uq_twin), run under the
# liballocs preload without the auditor.
# ---------------------------------------------------------------------------
function(add_linkpy_test name)
    cmake_parse_arguments(ARG "GENERATE_HEADERS;DLOPEN;PRELINK;UNIQTYPE" "LANG" "" ${ARGN})
    if(NOT ARG_LANG)
        set(ARG_LANG python)
    endif()

    if(ARG_LANG STREQUAL lua)
        set(ext "lua")
        set(hgen "${LINKPY_ROOT}/lua/luahgen.py")
        set(audit_lib audit_lua)
        set(template "${LINKPY_LUA_TEMPLATE}")
    else()
        set(ext "py")
        set(hgen "${LINKPY_ROOT}/cpython/pyhgen.py")
        set(audit_lib audit)
        set(template "${LINKPY_TEMPLATE}")
    endif()

    set(test_name "${ARG_LANG}_${name}")
    set(test_dir "${CMAKE_CURRENT_SOURCE_DIR}/${name}")
    set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    set(gen_dir "${work_dir}/gen")

    # main runs here. The auditor now generates and compiles its link stub in a
    # private temp dir (not ./dist under the working dir), so we only need the
    # working dir itself to exist for the source symlink below.
    file(MAKE_DIRECTORY "${work_dir}")

    # The embedded interpreter searches ./src (pycpputils.cpp adds it to sys.path;
    # luacpputils.cpp adds it to package.path), so link the test's module dir in.
    file(CREATE_LINK "${test_dir}/src" "${work_dir}/src" SYMBOLIC)

    if(ARG_GENERATE_HEADERS)
        # One <module>.<lang>.h per <module>.<lang>, derived from its type hints.
        set(include_dir "${work_dir}/include")
        file(GLOB sources CONFIGURE_DEPENDS "${test_dir}/src/*.${ext}")
        set(headers "")
        foreach(s ${sources})
            get_filename_component(mod "${s}" NAME_WE)   # e.g. mymod
            list(APPEND headers "${include_dir}/${mod}.${ext}.h")
        endforeach()
        add_custom_command(
            OUTPUT ${headers}
            COMMAND ${CMAKE_COMMAND} -E make_directory "${include_dir}"
            COMMAND ${PYTHON} "${hgen}" --src "${test_dir}/src" --out "${include_dir}"
            DEPENDS ${sources} "${hgen}" "${LINKPY_ROOT}/common/linktypes.py"
            COMMENT "linkpy ${ARG_LANG} test ${name}: generating .${ext}.h from type hints"
            VERBATIM)
    else()
        set(include_dir "${test_dir}/include")
        file(GLOB headers CONFIGURE_DEPENDS "${include_dir}/*.${ext}.h")
    endif()

    set(gen_sources "")
    foreach(header ${headers})
        get_filename_component(base "${header}" NAME)        # e.g. mytest.py.h
        string(REGEX REPLACE "\\.h$" ".c" gen_c "${base}")   # -> mytest.py.c
        list(APPEND gen_sources "${gen_dir}/${gen_c}")
    endforeach()

    # pystubgen emits the *.<lang>.c stubs and heap_hints.txt; declare the latter
    # so the build graph tracks it. DWARF is the sole source of types.
    add_custom_command(
        OUTPUT ${gen_sources} "${gen_dir}/heap_hints.txt"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${gen_dir}"
        COMMAND $<TARGET_FILE:pystubgen> "${include_dir}/" "${gen_dir}/"
        DEPENDS pystubgen ${headers}
        COMMENT "linkpy ${ARG_LANG} test ${name}: generating stubs"
        VERBATIM)

    add_library(${test_name}_init SHARED ${gen_sources})
    # Each test's init library is named libinit.so but lives in its own directory
    # (they share that SONAME). Compile with -g so the auditor recovers the
    # function signatures from the embedded DWARF (see INIT_DWARF_PATH below),
    # and at -O0 whatever the build type: the DWARF is the fixture, and the
    # optimiser rewrites it.
    set_target_properties(${test_name}_init PROPERTIES
        OUTPUT_NAME init
        LIBRARY_OUTPUT_DIRECTORY "${work_dir}")
    target_compile_options(${test_name}_init PRIVATE -g -O0)
    target_include_directories(${test_name}_init PRIVATE "${include_dir}" "${LINKPY_ROOT}/include")

    add_executable(${test_name}_main "${test_dir}/src/main.c")
    target_include_directories(${test_name}_main PRIVATE "${include_dir}" "${LINKPY_ROOT}/include")
    if(ARG_DLOPEN)
        # dlopen path: main resolves the foreign functions at RUNTIME via
        # dlopen("libinit.so") + dlsym, which the auditor's la_objsearch redirects
        # to the generated liblinkstub.so. So main must NOT link the init library
        # at load time -- it only needs libdl. The init library is still built (the
        # auditor reads its DWARF via INIT_DWARF_PATH), so depend on it to order
        # the build without creating a DT_NEEDED on it.
        target_link_libraries(${test_name}_main PRIVATE ${CMAKE_DL_LIBS})
        add_dependencies(${test_name}_main ${test_name}_init)
    else()
        target_link_libraries(${test_name}_main PRIVATE ${test_name}_init)
    endif()
    if(ARG_GENERATE_HEADERS)
        add_custom_target(${test_name}_headers DEPENDS ${headers})
        add_dependencies(${test_name}_main ${test_name}_headers)
    endif()

    # Command the audit library uses to JIT-compile linkstub.cpp into
    # liblinkstub.so, against the prebuilt marshaller and precompiled header
    # (linker/linkstub.cmake).
    linkstub_build_cmd(linkstub_cmd CALLEE ${ARG_LANG} INCLUDE_DIRS "${include_dir}")

    add_test(NAME ${test_name} COMMAND ${test_name}_main)
    set_tests_properties(${test_name} PROPERTIES
        WORKING_DIRECTORY "${work_dir}"
        ENVIRONMENT "LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache;LD_AUDIT=$<TARGET_FILE:${audit_lib}>;TEMPLATE_PATH=${template};LINKSTUB_BUILD_CMD=${linkstub_cmd};INIT_DWARF_PATH=$<TARGET_FILE:${test_name}_init>")

    if(ARG_UNIQTYPE AND LINKPY_UNIQTYPE)
        set(uq_args "")
        if(ARG_DLOPEN)
            list(APPEND uq_args DLOPEN)
        endif()
        if(ARG_GENERATE_HEADERS)
            list(APPEND uq_args HEADERS_TARGET ${test_name}_headers)
        endif()
        _add_linkpy_uq_twin(${test_name} EXT ${ext} FIXTURE "${test_dir}" WORK_DIR "${work_dir}"
            INCLUDE_DIR "${include_dir}" HEADERS ${headers} ${uq_args})
    endif()

    if(NOT ARG_PRELINK)
        return()
    endif()
    # Its own work directory: the stub libinit.so sits in ${work_dir}, and a
    # DLOPEN main loads ./libinit.so.
    set(prelinked_dir "${work_dir}_prelinked")
    file(MAKE_DIRECTORY "${prelinked_dir}")
    file(CREATE_LINK "${test_dir}/src" "${prelinked_dir}/src" SYMBOLIC)
    linkpy_prelink(${test_name}_prelink INIT ${test_name}_init CALLEE ${ARG_LANG}
        OUTPUT_DIR "${prelinked_dir}" INCLUDE_DIRS "${include_dir}"
        CHECK_PATH "${prelinked_dir}/src")

    add_executable(${test_name}_prelinked_main "${test_dir}/src/main.c")
    target_include_directories(${test_name}_prelinked_main PRIVATE "${include_dir}" "${LINKPY_ROOT}/include")
    if(ARG_DLOPEN)
        target_link_libraries(${test_name}_prelinked_main PRIVATE ${CMAKE_DL_LIBS})
        add_dependencies(${test_name}_prelinked_main ${test_name}_prelink)
    else()
        target_link_libraries(${test_name}_prelinked_main PRIVATE ${test_name}_prelink_lib)
    endif()
    if(ARG_GENERATE_HEADERS)
        add_dependencies(${test_name}_prelinked_main ${test_name}_headers)
    endif()

    # No LD_AUDIT, TEMPLATE_PATH, LINKSTUB_BUILD_CMD or INIT_DWARF_PATH.
    add_test(NAME ${test_name}_prelinked COMMAND ${test_name}_prelinked_main)
    set_tests_properties(${test_name}_prelinked PROPERTIES
        WORKING_DIRECTORY "${prelinked_dir}"
        ENVIRONMENT "LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-prelinked")
endfunction()

# ---------------------------------------------------------------------------
# linkpy_uq_stublib(<target> OUTPUT <dir>/<lib>.so EXT <py|lua> INCLUDE_DIR <dir>
#                   HEADERS <h>... META_BASE <dir> [HEADERS_TARGET <t>])
#
# A uniqtype-mode stub library: pystubgen --uniqtype's stubs (in <dir>/gen-<lib>)
# built by allocscc, its soname <lib>.so, linking the callee runtime
# linkpy_uq_<ext>. Built by the custom target <target>.
# ---------------------------------------------------------------------------
function(linkpy_uq_stublib target)
    cmake_parse_arguments(A "" "OUTPUT;EXT;INCLUDE_DIR;META_BASE;HEADERS_TARGET" "HEADERS" ${ARGN})
    get_filename_component(dir "${A_OUTPUT}" DIRECTORY)
    get_filename_component(lib "${A_OUTPUT}" NAME_WE)
    set(gen_dir "${dir}/gen-${lib}")
    set(runtime linkpy_uq_${A_EXT})
    set(gen_sources "")
    foreach(header ${A_HEADERS})
        get_filename_component(base "${header}" NAME)
        string(REGEX REPLACE "\\.h$" ".c" gen_c "${base}")
        list(APPEND gen_sources "${gen_dir}/${gen_c}")
    endforeach()
    list(APPEND gen_sources "${gen_dir}/linkpy_uq_init.c")
    add_custom_command(
        OUTPUT ${gen_sources} "${gen_dir}/heap_hints.txt"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${gen_dir}"
        COMMAND $<TARGET_FILE:pystubgen> --uniqtype "${A_INCLUDE_DIR}/" "${gen_dir}/"
        DEPENDS pystubgen ${A_HEADERS}
        COMMENT "linkpy ${target}: generating slot-table stubs"
        VERBATIM)
    # The runtime by path, with its soname as DT_NEEDED and an rpath to it,
    # and to the liballocs_dummyweaks.so allocscc links.
    # -Wno-attributes: CIL copies each stub's optimize("O1") into the casts of
    # its return value, where GCC warns that it does not apply, every build.
    linkpy_uq_allocscc("${A_OUTPUT}" SOURCES ${gen_sources}
        INCLUDE_DIRS "${A_INCLUDE_DIR}" "${LINKPY_ROOT}/uniqtype" FLAGS -Wno-attributes
        LINK -shared -Wl,-soname,${lib}.so $<TARGET_FILE:${runtime}>
             -Wl,-rpath,$<TARGET_FILE_DIR:${runtime}>:${LINKPY_LIBALLOCS_DIR}/lib
        DEPENDS ${runtime} META_BASE "${A_META_BASE}")
    add_custom_target(${target} ALL DEPENDS "${A_OUTPUT}")
    if(A_HEADERS_TARGET)
        add_dependencies(${target} ${A_HEADERS_TARGET})
    endif()
endfunction()

# ---------------------------------------------------------------------------
# _add_linkpy_uq_twin(<test> EXT <py|lua> FIXTURE <dir> WORK_DIR <dir>
#                     INCLUDE_DIR <dir> HEADERS <h>... [DLOPEN] [HEADERS_TARGET <t>]
#                     [NAME <name>] [REFUSED <regex> | CHECK <script>])
#
# <test>_uniqtype for add_linkpy_test: a libinit.so from linkpy_uq_stublib
# (the types are liballocs', read from its -meta.so) and the fixture's main
# against it. It runs in <work>_uniqtype with the liballocs runtime and no
# auditor: no LD_AUDIT, TEMPLATE_PATH, LINKSTUB_BUILD_CMD or INIT_DWARF_PATH.
# With NAME, a uniqtype-only test of that name, run in <work> itself. With
# REFUSED, the test is that the load is refused with a line matching <regex>
# (check_refused.sh). With CHECK, the test is `sh <script> <main>`.
# ---------------------------------------------------------------------------
function(_add_linkpy_uq_twin test)
    cmake_parse_arguments(A "DLOPEN" "EXT;FIXTURE;WORK_DIR;INCLUDE_DIR;HEADERS_TARGET;NAME;REFUSED;CHECK" "HEADERS" ${ARGN})
    set(name "${test}_uniqtype")
    set(dir "${A_WORK_DIR}_uniqtype")
    if(A_NAME)
        set(name "${A_NAME}")
        set(dir "${A_WORK_DIR}")
    endif()
    file(MAKE_DIRECTORY "${dir}")
    file(CREATE_LINK "${A_FIXTURE}/src" "${dir}/src" SYMBOLIC)

    set(headers_target "")
    if(A_HEADERS_TARGET)
        set(headers_target HEADERS_TARGET ${A_HEADERS_TARGET})
    endif()
    linkpy_uq_stublib(${name}_init OUTPUT "${dir}/libinit.so" EXT ${A_EXT}
        INCLUDE_DIR "${A_INCLUDE_DIR}" HEADERS ${A_HEADERS} META_BASE "${dir}/meta" ${headers_target})
    add_library(${name}_lib SHARED IMPORTED)
    set_target_properties(${name}_lib PROPERTIES
        IMPORTED_LOCATION "${dir}/libinit.so" IMPORTED_SONAME libinit.so)
    add_dependencies(${name}_lib ${name}_init)

    add_executable(${name}_main "${A_FIXTURE}/src/main.c")
    target_include_directories(${name}_main PRIVATE "${A_INCLUDE_DIR}" "${LINKPY_ROOT}/uniqtype")
    # PIE (g++-16 does not default to it): a non-PIE main taking a stub's
    # address would make its own PLT entry the function's address, which
    # liballocs has no type for.
    set_target_properties(${name}_main PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_options(${name}_main PRIVATE -pie)
    # Linked by the C++ driver: the runtime needs its compiler's libgcc_s,
    # which the system C driver's own directory shadows at link time.
    set_target_properties(${name}_main PROPERTIES LINKER_LANGUAGE CXX)
    if(A_DLOPEN)
        target_link_libraries(${name}_main PRIVATE ${CMAKE_DL_LIBS})
        add_dependencies(${name}_main ${name}_init)
    else()
        target_link_libraries(${name}_main PRIVATE ${name}_lib)
    endif()

    if(A_REFUSED)
        add_test(NAME ${name} COMMAND sh "${LINKPY_TESTS_DIR}/uniqtype/check_refused.sh"
                                         "${A_REFUSED}" $<TARGET_FILE:${name}_main>)
    elseif(A_CHECK)
        add_test(NAME ${name} COMMAND sh "${A_CHECK}" $<TARGET_FILE:${name}_main>)
    else()
        add_test(NAME ${name} COMMAND ${name}_main)
    endif()
    set_tests_properties(${name} PROPERTIES
        WORKING_DIRECTORY "${dir}"
        ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq")
endfunction()

# ---------------------------------------------------------------------------
# add_linkpy_typecheck_tests(LANG <python|lua>)
#
# Register the four typecheck tests for a language against its typecheck/ fixture:
#   <lang>_typecheck_good   — fully annotated, passes --strict.
#   <lang>_typecheck_lmap   — same fixture via the colon-delimited signatures on
#                             stdin (the form the *linkchk runner feeds in).
#   <lang>_typecheck_bad    — clashes + a missing function; expected to fail.
#   <lang>_typecheck_runner — the C++ runner end to end: recover signatures from
#                             the struct_arg stub's DWARF and pipe to the checker.
# Identical across languages bar the tool, the runner, and the fixture dir.
# ---------------------------------------------------------------------------
function(add_linkpy_typecheck_tests)
    cmake_parse_arguments(ARG "" "LANG" "" ${ARGN})
    if(ARG_LANG STREQUAL lua)
        set(tool "${LINKPY_ROOT}/lua/luatypecheck.py")
        set(runner lualinkchk)
    else()
        set(tool "${LINKPY_ROOT}/cpython/pytypecheck.py")
        set(runner linkpychk)
    endif()

    add_test(NAME ${ARG_LANG}_typecheck_good COMMAND ${PYTHON} "${tool}"
        --src "${CMAKE_CURRENT_SOURCE_DIR}/typecheck/good/src"
        --include "${CMAKE_CURRENT_SOURCE_DIR}/typecheck/good/include" --strict)

    # The lmap mode reads stdin, which add_test cannot redirect, so drive it
    # through a shell (cmake -P) that feeds the DWARF-shaped signatures in.
    add_test(NAME ${ARG_LANG}_typecheck_lmap COMMAND ${CMAKE_COMMAND}
        -DPYTHON=${PYTHON} -DTOOL=${tool}
        -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/typecheck/good/src
        -P ${LINKPY_LMAP_CHECK})

    add_test(NAME ${ARG_LANG}_typecheck_bad COMMAND ${PYTHON} "${tool}"
        --src "${CMAKE_CURRENT_SOURCE_DIR}/typecheck/bad/src"
        --include "${CMAKE_CURRENT_SOURCE_DIR}/typecheck/bad/include")
    set_tests_properties(${ARG_LANG}_typecheck_bad PROPERTIES WILL_FAIL TRUE)

    # End-to-end runner: reuse this language's struct_arg stub library (built with
    # -g, so it carries describe(struct Point) in DWARF) and confirm its source is
    # a good candidate via the recover -> to_string -> typecheck path.
    add_test(NAME ${ARG_LANG}_typecheck_runner COMMAND $<TARGET_FILE:${runner}>
        $<TARGET_FILE:${ARG_LANG}_struct_arg_init>
        "${CMAKE_CURRENT_SOURCE_DIR}/struct_arg/src")
endfunction()

# ---------------------------------------------------------------------------
# By-reference tests (Python only): a C caller hands a *pointer* to a liballocs-
# typed struct to a Python function, which mutates the live C struct through a
# pycallocs proxy. Needs the liballocs runtime; OFF by default. Defined here,
# invoked from tests/linker/cpython/. (No Lua analogue: the Lua path has no proxy.)
# ---------------------------------------------------------------------------
option(LINKPY_BYREF_TESTS "Register linkpy by-reference (pointer-arg) tests" OFF)

# The liballocs paths (LINKPY_LIBALLOCS_DIR, LINKPY_ALLOCSCC, ...) are set in
# linker/CMakeLists.txt: the uniqtype mode needs them before this file.
set(LINKPY_ALLOCS_PYTHONPATH "${PYCALLOCS_ROOT}"
    CACHE PATH "directory containing the importable `allocs` extension")
set(LINKPY_LUAPROXY_DIR "${PYCALLOCS_ROOT}/vmextensions/lua/build"
    CACHE PATH "directory containing luaproxy.so (the Lua vmextension)")

# Like add_linkpy_test, but builds main with allocscc (typed heap) and runs it
# under the liballocs preload with the VM's proxy extension reachable (`allocs`
# importable for Python, luaproxy.so on LUA_CPATH for Lua), so the trampoline
# can build a proxy from the pointer argument.
#
# With UNIQTYPE (and LINKPY_UNIQTYPE on), also <lang>_<name>_uniqtype: an
# allocscc-built main against a uniqtype-mode libinit.so (linkpy_uq_stublib),
# run in <work>_uniqtype with the same env but for the auditor's: no LD_AUDIT,
# TEMPLATE_PATH, LINKSTUB_BUILD_CMD or INIT_DWARF_PATH.
function(add_linkpy_byref_test name)
    cmake_parse_arguments(ARG "UNIQTYPE" "LANG" "" ${ARGN})
    if(NOT ARG_LANG)
        set(ARG_LANG python)
    endif()

    if(ARG_LANG STREQUAL lua)
        set(ext "lua")
        set(audit_lib audit_lua)
        set(template "${LINKPY_LUA_TEMPLATE}")
        # The linkstub's embedded Lua require()s luaproxy for pointer args.
        set(vm_env "LUA_CPATH=${LINKPY_LUAPROXY_DIR}/?.so")
    else()
        set(ext "py")
        set(audit_lib audit)
        set(template "${LINKPY_TEMPLATE}")
        set(vm_env "PYTHONPATH=${LINKPY_ALLOCS_PYTHONPATH}")
    endif()

    set(test_name "${ARG_LANG}_${name}")
    set(test_dir "${CMAKE_CURRENT_SOURCE_DIR}/${name}")
    set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    set(gen_dir "${work_dir}/gen")
    set(include_dir "${test_dir}/include")

    file(MAKE_DIRECTORY "${work_dir}")
    file(CREATE_LINK "${test_dir}/src" "${work_dir}/src" SYMBOLIC)

    file(GLOB headers CONFIGURE_DEPENDS "${include_dir}/*.${ext}.h")
    set(gen_sources "")
    foreach(header ${headers})
        get_filename_component(base "${header}" NAME)
        string(REGEX REPLACE "\\.h$" ".c" gen_c "${base}")
        list(APPEND gen_sources "${gen_dir}/${gen_c}")
    endforeach()

    add_custom_command(
        OUTPUT ${gen_sources} "${gen_dir}/heap_hints.txt"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${gen_dir}"
        COMMAND $<TARGET_FILE:pystubgen> "${include_dir}/" "${gen_dir}/"
        DEPENDS pystubgen ${headers}
        COMMENT "linkpy byref test ${test_name}: generating stubs"
        VERBATIM)

    add_library(${test_name}_init SHARED ${gen_sources})
    set_target_properties(${test_name}_init PROPERTIES
        OUTPUT_NAME init
        LIBRARY_OUTPUT_DIRECTORY "${work_dir}")
    target_compile_options(${test_name}_init PRIVATE -g -O0)
    target_include_directories(${test_name}_init PRIVATE "${include_dir}")

    # Build main with allocscc so its malloc'd struct carries a liballocs type.
    set(main_exe "${work_dir}/${test_name}_main")
    add_custom_command(
        OUTPUT "${main_exe}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${work_dir}/meta"
        COMMAND ${CMAKE_COMMAND} -E env "LIBALLOCS=${LINKPY_LIBALLOCS_DIR}"
                "LIBALLOCS_OCAML_PREFIX=${LINKPY_OCAML_PREFIX}" "META_BASE=${work_dir}/meta"
                "${LINKPY_ALLOCSCC}" -std=gnu11 -g
                "-I${include_dir}" "${test_dir}/src/main.c"
                -o "${main_exe}" "-L${work_dir}" -linit "-Wl,-rpath,${work_dir}"
        DEPENDS "${test_dir}/src/main.c" ${test_name}_init
        COMMENT "linkpy byref test ${test_name}: building main with allocscc"
        VERBATIM)
    add_custom_target(${test_name}_main ALL DEPENDS "${main_exe}")

    linkstub_build_cmd(linkstub_cmd CALLEE ${ARG_LANG} INCLUDE_DIRS "${include_dir}")

    add_test(NAME ${test_name} COMMAND "${main_exe}")
    set_tests_properties(${test_name} PROPERTIES
        WORKING_DIRECTORY "${work_dir}"
        ENVIRONMENT "LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache;LD_AUDIT=$<TARGET_FILE:${audit_lib}>;TEMPLATE_PATH=${template};LINKSTUB_BUILD_CMD=${linkstub_cmd};INIT_DWARF_PATH=${work_dir}/libinit.so;META_BASE=${work_dir}/meta;LD_PRELOAD=${LINKPY_LIBALLOCS_PRELOAD}:${LINKPY_BASETYPES_PROVIDER};${vm_env};LD_LIBRARY_PATH=${LINKPY_LIBALLOCS_DIR}/lib;GLIBC_TUNABLES=glibc.rtld.optional_static_tls=524288")

    if(NOT (ARG_UNIQTYPE AND LINKPY_UNIQTYPE))
        return()
    endif()
    set(uq_name "${test_name}_uniqtype")
    set(uq_dir "${work_dir}_uniqtype")
    file(MAKE_DIRECTORY "${uq_dir}")
    file(CREATE_LINK "${test_dir}/src" "${uq_dir}/src" SYMBOLIC)
    linkpy_uq_stublib(${uq_name}_init OUTPUT "${uq_dir}/libinit.so" EXT ${ext}
        INCLUDE_DIR "${include_dir}" HEADERS ${headers} META_BASE "${uq_dir}/meta")
    # Its -meta.so beside libinit.so's, under the META_BASE the test runs with.
    # allocscc links with the system C driver, which links its own libgcc_s,
    # older than the runtime (built by the C++ compiler) needs: the C++
    # compiler's directories, its libgcc_s among them, go first as -L, so its
    # copy wins. -rpath-link would not do: ld takes the one already linked.
    set(uq_main "${uq_dir}/${uq_name}_main")
    list(TRANSFORM CMAKE_CXX_IMPLICIT_LINK_DIRECTORIES PREPEND "-L" OUTPUT_VARIABLE uq_cxx_dirs)
    linkpy_uq_allocscc("${uq_main}" SOURCES "${test_dir}/src/main.c" INCLUDE_DIRS "${include_dir}"
        LINK ${uq_cxx_dirs} "-L${uq_dir}" -linit "-Wl,-rpath,${uq_dir}"
        DEPENDS "${uq_dir}/libinit.so" ${uq_name}_init META_BASE "${uq_dir}/meta")
    add_custom_target(${uq_name}_main ALL DEPENDS "${uq_main}")

    add_test(NAME ${uq_name} COMMAND "${uq_main}")
    set_tests_properties(${uq_name} PROPERTIES
        WORKING_DIRECTORY "${uq_dir}"
        ENVIRONMENT "LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;${LINKPY_UQ_ENV};${vm_env};META_BASE=${uq_dir}/meta")
endfunction()

# ---------------------------------------------------------------------------
# linkpy_run_with_allocs(<test>)
#
# Runs a test of add_linkpy_test under liballocs, with the allocs extension on
# Python's path and the types of <test>_main, which has debugging information, under
# the META_BASE it runs with.
# ---------------------------------------------------------------------------
function(linkpy_run_with_allocs test)
    set(meta "${CMAKE_CURRENT_BINARY_DIR}/${test}_meta")
    add_custom_command(TARGET ${test}_main POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${meta}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${meta}"
        COMMAND make -s -f "${LINKPY_LIBALLOCS_DIR}/tools/Makefile.meta" "META_BASE=${meta}"
                "${meta}$<TARGET_FILE:${test}_main>-meta.so" > "${meta}/log" 2>&1
        COMMENT "linkpy ${test}: liballocs' types"
        VERBATIM)
    get_test_property(${test} ENVIRONMENT env)
    set_tests_properties(${test} PROPERTIES ENVIRONMENT
        "${env};META_BASE=${meta};PYTHONPATH=${LINKPY_ALLOCS_PYTHONPATH};LD_PRELOAD=${LINKPY_LIBALLOCS_PRELOAD}:${LINKPY_BASETYPES_PROVIDER};LD_LIBRARY_PATH=${LINKPY_LIBALLOCS_DIR}/lib;GLIBC_TUNABLES=glibc.rtld.optional_static_tls=524288")
endfunction()

# ---------------------------------------------------------------------------
# add_linkpy_alaska_twin(<name> [ALLOCS])
#
# python_<name>_alaska: the program of add_linkpy_test's python_<name>, compiled by
# Alaska with WITH_ALASKA defined, so that all pointers to its heap are handles. With
# ALLOCS it runs as linkpy_run_with_allocs has it, with an extension that was built for
# Alaska. Needs LINKPY_ALASKA_TESTS and the paths below.
# ---------------------------------------------------------------------------
option(LINKPY_ALASKA_TESTS "Register linkpy tests of C that Alaska compiled" OFF)
set(LINKPY_ALASKA_DIR "${PYCALLOCS_ROOT}/contrib/alaska" CACHE PATH "a built Alaska, with its LLVM")
set(LINKPY_ALASKA_CONFIG alaska-refcount-gc-anchorage CACHE STRING "which of its runtimes")
set(LINKPY_ALASKA_ALLOCS_PYTHONPATH "${PYCALLOCS_ROOT}"
    CACHE PATH "directory containing an `allocs` extension that was built for Alaska")

function(add_linkpy_alaska_twin name)
    cmake_parse_arguments(ARG "ALLOCS" "" "" ${ARGN})
    if(NOT LINKPY_ALASKA_TESTS)
        return()
    endif()
    set(test python_${name}_alaska)
    set(dir "${CMAKE_CURRENT_SOURCE_DIR}/${name}")
    set(work "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    set(alaska "${LINKPY_ALASKA_DIR}/opt/${LINKPY_ALASKA_CONFIG}")
    set(llvm "${LINKPY_ALASKA_DIR}/opt/llvm")
    set(main "${work}/${test}_main")
    set(meta "${work}/alaska_meta")
    set(types "")
    if(ARG_ALLOCS)
        set(types COMMAND make -s -f "${LINKPY_LIBALLOCS_DIR}/tools/Makefile.meta" "META_BASE=${meta}"
                "${meta}${main}-meta.so" > "${work}/alaska_meta.log" 2>&1)
    endif()
    file(GLOB headers CONFIGURE_DEPENDS "${dir}/include/*.h")
    add_custom_command(OUTPUT "${main}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${meta}"
        COMMAND ${CMAKE_COMMAND} -E env "PATH=${llvm}/bin:${LINKPY_ALASKA_DIR}/opt/gllvm/bin:$ENV{PATH}"
                "LD_LIBRARY_PATH=${alaska}/lib:${llvm}/lib"
                "${alaska}/bin/alaska" -DWITH_ALASKA -std=gnu11 -O2 -g "-I${dir}/include" "-I${LINKPY_ROOT}/include"
                "${dir}/src/main.c" -o "${main}" "-L${work}" -linit "-Wl,-rpath,${work}" -lpthread
                > "${work}/alaska.log" 2>&1
        ${types}
        DEPENDS "${dir}/src/main.c" ${headers} "${LINKPY_ROOT}/include/linkpy.h" "${LINKPY_TESTS_DIR}/cpython/memory.h"
                python_${name}_init "${alaska}/bin/alaska" "${alaska}/lib/libalaska.so"
        # The driver leaves its intermediates, named for main.c, in the working directory.
        WORKING_DIRECTORY "${work}"
        COMMENT "linkpy ${test}: building main with alaska"
        VERBATIM)
    add_custom_target(${test}_main ALL DEPENDS "${main}")
    get_test_property(python_${name} ENVIRONMENT env)
    set(libs "${alaska}/lib")
    if(ARG_ALLOCS)
        list(FILTER env EXCLUDE REGEX "^(PYTHONPATH|META_BASE|LD_LIBRARY_PATH)=")
        list(APPEND env "PYTHONPATH=${LINKPY_ALASKA_ALLOCS_PYTHONPATH}" "META_BASE=${meta}")
        string(APPEND libs ":${LINKPY_LIBALLOCS_DIR}/lib")
    endif()
    add_test(NAME ${test} COMMAND "${main}")
    set_tests_properties(${test} PROPERTIES WORKING_DIRECTORY "${work}"
        ENVIRONMENT "${env};LD_LIBRARY_PATH=${libs}" TIMEOUT 300)
endfunction()

# ---------------------------------------------------------------------------
# add_linkpy_cross_test(<name> HOST <python|lua> CALLEE <python|lua>
#                       [PASS_REGEX <re>] [PRELINK])
#
# Cross-language fixture: <name>/include/*.<callee-ext>.h and
# <name>/src/*.<callee-ext> exactly as add_linkpy_test, but the caller is a
# HOST-language script (<name>/src/app.py or app.lua) instead of a C main. The
# callee auditor JIT-compiles the linkstub with host bindings appended
# (LINKPY_HOST_LANG + HOST_TEMPLATE_PATH), and the app reaches them through the
# linkpy helper (linkpy.py / linkpy.lua). The user's C header types remain the
# by-value ABI pivot between the two VMs.
#
# The linkstub compiles BOTH marshalling .cpp files (both headers are in the
# TU) but links ONLY the callee VM's library: host VM symbols stay undefined
# and resolve from the host interpreter binary (CPython is -export-dynamic;
# lua is -Wl,-E / linked against a shared liblua).
#
# PASS_REGEX registers the test as a negative one: the run is expected to die
# in the auditor with that diagnostic (PASS_REGULAR_EXPRESSION tolerates the
# abort exit, unlike WILL_FAIL).
#
# With UNIQTYPE (and LINKPY_UNIQTYPE on), also cross_<name>_uniqtype: the same
# app against a uniqtype-mode libinit.so (linkpy_uq_stublib), run in
# <work>_uniqtype under the liballocs preload without the auditor, the host
# module (_linkpy_uq on PYTHONPATH, linkpy_uq on LUA_CPATH) beside the linkpy
# helper. PASS_REGEX applies to it too: the host module refuses what the
# auditor would.
#
# BYREF marks a by-reference fixture: any <fixture>/clib/*.c helpers are built
# into <work>/<name>.so with allocscc (typed heap + META_BASE symbol metadata,
# so the host VM can mint proxied C objects from them), and the test runs with
# LINKPY_CROSS_BYREF=1 under the liballocs preload with both proxy extensions
# reachable. Register BYREF fixtures only under LINKPY_BYREF_TESTS.
#
# With PRELINK, also cross_<name>_prelinked: the same app against the linkstub
# linkpygen built ahead of time (linkpy_prelink, HOST and the callee's check),
# run without the auditor. With PASS_REGEX, that test runs linkpygen itself,
# expected to fail with the same diagnostic: a rejected linkstub cannot be a
# build step.
#
# Three optional arguments let one fixture run under a second interpreter (the
# benchmark fixtures do: the same by-reference app under stock Lua and under
# the contrib/lua fork). The work directory and the target names always derive
# from <name>:
#   FIXTURE <dir>            source directory, default <name>
#   LUA_INTERP <path>        the Lua HOST interpreter, default LINKPY_LUA_INTERP
#   LUA_HOST_CFLAGS <flags>  compile flags of that interpreter's headers, which
#                            the host wrappers compile against; default the
#                            system Lua's (LUA_CFLAGS_STR). For the contrib/lua
#                            fork add -DLUA_USE_LIBALLOCS: without it the
#                            wrapper's native-foreign-value fast path
#                            (lua_toforeignaddr) is not compiled
# ---------------------------------------------------------------------------
find_program(LINKPY_LUA_INTERP NAMES lua5.5 lua5.4 lua5.3 lua
    HINTS "${LINKPY_ROOT}/../contrib/lua"
    DOC "Lua interpreter used as the HOST in cross-language tests")
set(LINKPY_POLYLUA_INTERP "${PYCALLOCS_ROOT}/contrib/lua/lua" CACHE FILEPATH
    "the contrib/lua fork built with LIBALLOCS_CONFIG=1 (native foreign values)")

function(add_linkpy_cross_test name)
    cmake_parse_arguments(ARG "BYREF;PRELINK;UNIQTYPE"
        "HOST;CALLEE;PASS_REGEX;FIXTURE;LUA_INTERP;LUA_HOST_CFLAGS" "" ${ARGN})
    set(fixture "${name}")
    if(ARG_FIXTURE)
        set(fixture "${ARG_FIXTURE}")
    endif()
    set(lua_interp "${LINKPY_LUA_INTERP}")
    if(ARG_LUA_INTERP)
        set(lua_interp "${ARG_LUA_INTERP}")
    endif()
    set(lua_host_cflags "${LUA_CFLAGS_STR}")
    if(ARG_LUA_HOST_CFLAGS)
        set(lua_host_cflags "${ARG_LUA_HOST_CFLAGS}")
    endif()

    # Callee seams (mirror add_linkpy_test): the stub-header suffix, auditor,
    # VM template, and the VM the linkstub links.
    if(ARG_CALLEE STREQUAL lua)
        set(ext "lua")
        set(audit_lib audit_lua)
        set(template "${LINKPY_LUA_TEMPLATE}")
    else()
        set(ext "py")
        set(audit_lib audit)
        set(template "${LINKPY_TEMPLATE}")
    endif()

    # Host seams: prologue template, the interpreter command, and the env that
    # lets the app import/require the linkpy helper. (The host VM's headers but
    # not its library go into the build command: linkstub_build_cmd.)
    if(ARG_HOST STREQUAL python)
        set(host_template "${LINKPY_ROOT}/cpython/template_host_py.cpp")
        set(run_cmd "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/${fixture}/src/app.py")
        # The allocs/elflib path is only exercised by BYREF fixtures but is
        # harmless otherwise.
        set(helper_env "PYTHONPATH=${LINKPY_ROOT}/cpython:${LINKPY_ALLOCS_PYTHONPATH}")
    else()
        if(NOT lua_interp)
            message(STATUS "linkpy: cross test ${name} skipped (no lua interpreter found)")
            return()
        endif()
        set(host_template "${LINKPY_ROOT}/lua/template_host_lua.cpp")
        set(run_cmd "${lua_interp}" "${CMAKE_CURRENT_SOURCE_DIR}/${fixture}/src/app.lua")
        # No ';;' default-path suffix: a ';' cannot survive CMake's ENVIRONMENT
        # list escaping intact, and the apps only require the linkpy helper.
        set(helper_env "LUA_PATH=${LINKPY_ROOT}/lua/?.lua")
    endif()

    set(test_name "cross_${name}")
    set(test_dir "${CMAKE_CURRENT_SOURCE_DIR}/${fixture}")
    set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    set(gen_dir "${work_dir}/gen")
    set(include_dir "${test_dir}/include")

    file(MAKE_DIRECTORY "${work_dir}")
    # The callee VM inside the linkstub searches ./src for the scripting module.
    file(CREATE_LINK "${test_dir}/src" "${work_dir}/src" SYMBOLIC)

    file(GLOB headers CONFIGURE_DEPENDS "${include_dir}/*.${ext}.h")
    set(gen_sources "")
    foreach(header ${headers})
        get_filename_component(base "${header}" NAME)        # e.g. mytest.lua.h
        string(REGEX REPLACE "\\.h$" ".c" gen_c "${base}")   # -> mytest.lua.c
        list(APPEND gen_sources "${gen_dir}/${gen_c}")
    endforeach()

    add_custom_command(
        OUTPUT ${gen_sources} "${gen_dir}/heap_hints.txt"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${gen_dir}"
        COMMAND $<TARGET_FILE:pystubgen> "${include_dir}/" "${gen_dir}/"
        DEPENDS pystubgen ${headers}
        COMMENT "linkpy cross test ${name}: generating stubs"
        VERBATIM)

    add_library(${test_name}_init SHARED ${gen_sources})
    set_target_properties(${test_name}_init PROPERTIES
        OUTPUT_NAME init
        LIBRARY_OUTPUT_DIRECTORY "${work_dir}")
    target_compile_options(${test_name}_init PRIVATE -g -O0)
    target_include_directories(${test_name}_init PRIVATE "${include_dir}")

    # By-reference extras: allocscc-built typed helper libraries the host VM
    # creates proxied C objects from, plus the liballocs runtime environment.
    set(byref_env "")
    if(ARG_BYREF)
        set(byref_meta "${work_dir}/meta")
        file(GLOB clib_sources CONFIGURE_DEPENDS "${test_dir}/clib/*.c")
        set(clib_sos "")
        foreach(csrc ${clib_sources})
            get_filename_component(cname "${csrc}" NAME_WE)
            set(cso "${work_dir}/${cname}.so")
            add_custom_command(
                OUTPUT "${cso}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${byref_meta}"
                COMMAND ${CMAKE_COMMAND} -E env "LIBALLOCS=${LINKPY_LIBALLOCS_DIR}"
                        "LIBALLOCS_OCAML_PREFIX=${LINKPY_OCAML_PREFIX}"
                        "META_BASE=${byref_meta}"
                        "${LINKPY_ALLOCSCC}" -std=gnu11 -g -fPIC -shared
                        "${csrc}" -o "${cso}"
                DEPENDS "${csrc}"
                COMMENT "linkpy cross byref ${name}: building ${cname}.so with allocscc"
                VERBATIM)
            list(APPEND clib_sos "${cso}")
        endforeach()
        add_custom_target(${test_name}_clibs ALL DEPENDS ${clib_sos})

        # LUA_CPATH serves whichever side is Lua: the host state extracting
        # addresses, or the callee state re-proxying them.
        set(byref_env ";LINKPY_CROSS_BYREF=1;LD_PRELOAD=${LINKPY_LIBALLOCS_PRELOAD}:${LINKPY_BASETYPES_PROVIDER};LD_LIBRARY_PATH=${LINKPY_LIBALLOCS_DIR}/lib;GLIBC_TUNABLES=glibc.rtld.optional_static_tls=524288;META_BASE=${byref_meta};LUA_CPATH=${LINKPY_LUAPROXY_DIR}/?.so")
    endif()

    # Both marshallers, both VMs' headers, the callee VM's library only
    # (linkstub_build_cmd, linker/linkstub.cmake).
    linkstub_build_cmd(linkstub_cmd CALLEE ${ARG_CALLEE} HOST ${ARG_HOST}
        INCLUDE_DIRS "${include_dir}" LUA_HOST_CFLAGS "${lua_host_cflags}")

    add_test(NAME ${test_name} COMMAND ${run_cmd})
    set_tests_properties(${test_name} PROPERTIES
        WORKING_DIRECTORY "${work_dir}"
        ENVIRONMENT "LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache;LD_AUDIT=$<TARGET_FILE:${audit_lib}>;TEMPLATE_PATH=${template};HOST_TEMPLATE_PATH=${host_template};LINKPY_HOST_LANG=${ARG_HOST};LINKSTUB_BUILD_CMD=${linkstub_cmd};INIT_DWARF_PATH=$<TARGET_FILE:${test_name}_init>;${helper_env}${byref_env}")
    if(ARG_PASS_REGEX)
        set_tests_properties(${test_name} PROPERTIES
            PASS_REGULAR_EXPRESSION "${ARG_PASS_REGEX}")
    endif()

    if(ARG_UNIQTYPE AND LINKPY_UNIQTYPE)
        set(uq_name "${test_name}_uniqtype")
        set(uq_dir "${work_dir}_uniqtype")
        file(MAKE_DIRECTORY "${uq_dir}")
        file(CREATE_LINK "${test_dir}/src" "${uq_dir}/src" SYMBOLIC)
        linkpy_uq_stublib(${uq_name}_init OUTPUT "${uq_dir}/libinit.so" EXT ${ext}
            INCLUDE_DIR "${include_dir}" HEADERS ${headers} META_BASE "${uq_dir}/meta")
        if(ARG_HOST STREQUAL python)
            set(uq_env "PYTHONPATH=${LINKPY_ROOT}/cpython:${LINKPY_UQ_PYTHON_DIR}:${LINKPY_ALLOCS_PYTHONPATH}")
            set(uq_cpath "")
        else()
            # The Python callee's allocs, for a by-reference argument.
            set(uq_env "${helper_env};PYTHONPATH=${LINKPY_ALLOCS_PYTHONPATH}")
            set(uq_cpath "${LINKPY_UQ_LUA_DIR}/?.so")
        endif()
        if(ARG_BYREF)
            # The helpers beside libinit.so, their -meta.so under its META_BASE.
            file(GLOB clib_sources CONFIGURE_DEPENDS "${test_dir}/clib/*.c")
            set(clib_sos "")
            foreach(csrc ${clib_sources})
                get_filename_component(cname "${csrc}" NAME_WE)
                linkpy_uq_allocscc("${uq_dir}/${cname}.so" SOURCES "${csrc}" LINK -shared
                    META_BASE "${uq_dir}/meta")
                list(APPEND clib_sos "${uq_dir}/${cname}.so")
            endforeach()
            add_custom_target(${uq_name}_clibs ALL DEPENDS ${clib_sos})
            string(APPEND uq_env ";LINKPY_CROSS_BYREF=1")
            # \; is a ';' in the variable, not a new one.
            if(uq_cpath)
                string(APPEND uq_cpath "\\;")
            endif()
            string(APPEND uq_cpath "${LINKPY_LUAPROXY_DIR}/?.so")
        endif()
        if(uq_cpath)
            string(APPEND uq_env ";LUA_CPATH=${uq_cpath}")
        endif()
        add_test(NAME ${uq_name} COMMAND ${run_cmd})
        set_tests_properties(${uq_name} PROPERTIES
            WORKING_DIRECTORY "${uq_dir}"
            ENVIRONMENT "${LINKPY_UQ_ENV};META_BASE=${uq_dir}/meta;LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-uq;${uq_env}")
        if(ARG_PASS_REGEX)
            set_tests_properties(${uq_name} PROPERTIES
                PASS_REGULAR_EXPRESSION "${ARG_PASS_REGEX}")
        endif()
    endif()

    if(NOT ARG_PRELINK)
        return()
    endif()
    # Its own work directory: the app loads ./libinit.so.
    set(prelinked_dir "${work_dir}_prelinked")
    file(MAKE_DIRECTORY "${prelinked_dir}")
    file(CREATE_LINK "${test_dir}/src" "${prelinked_dir}/src" SYMBOLIC)
    if(ARG_PASS_REGEX)
        add_test(NAME ${test_name}_prelinked
            COMMAND sh "${LINKPY_TESTS_DIR}/cross/check_prelink_rejected.sh"
                    "${ARG_PASS_REGEX}" "${prelinked_dir}/libinit.so"
                    $<TARGET_FILE:linkpygen> --callee ${ARG_CALLEE}
                    --init $<TARGET_FILE:${test_name}_init>
                    --template "${template}" --host ${ARG_HOST} --host-template "${host_template}"
                    --check-path "${prelinked_dir}/src" --build-cmd "${linkstub_cmd}"
                    -o "${prelinked_dir}/libinit.so")
        set_tests_properties(${test_name}_prelinked PROPERTIES
            WORKING_DIRECTORY "${prelinked_dir}")
        return()
    endif()
    set(byref "")
    if(ARG_BYREF)
        set(byref CROSS_BYREF)
    endif()
    linkpy_prelink(${test_name}_prelink INIT ${test_name}_init CALLEE ${ARG_CALLEE}
        HOST ${ARG_HOST} ${byref} OUTPUT_DIR "${prelinked_dir}" INCLUDE_DIRS "${include_dir}"
        LUA_HOST_CFLAGS "${lua_host_cflags}" CHECK_PATH "${prelinked_dir}/src")

    # No LD_AUDIT, TEMPLATE_PATH, HOST_TEMPLATE_PATH, LINKPY_HOST_LANG,
    # LINKSTUB_BUILD_CMD or INIT_DWARF_PATH.
    add_test(NAME ${test_name}_prelinked COMMAND ${run_cmd})
    set_tests_properties(${test_name}_prelinked PROPERTIES
        WORKING_DIRECTORY "${prelinked_dir}"
        ENVIRONMENT "LINKPY_CACHE_DIR=${CMAKE_BINARY_DIR}/linkpy-cache-prelinked;${helper_env}${byref_env}")
endfunction()
