# Drive builds of third-party subprojects: cpython, liballocs, alaska.
# Path variables and validation live in the root CMakeLists.txt; only build targets
# and their dep-target lists are set here and propagated up via PARENT_SCOPE.

# ---------------------------------------------------------------------------
# cpython (bundled Python — configure + build when the in-tree binary is absent)
# ---------------------------------------------------------------------------
set(_CPYTHON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/cpython")
set(_CPYTHON_PYTHON "${_CPYTHON_DIR}/python")

set(_CPYTHON_DEP_TARGET "")
if(NOT EXISTS "${_CPYTHON_PYTHON}")
    if(NOT EXISTS "${_CPYTHON_DIR}/configure")
        message(FATAL_ERROR
            "cpython binary not found and configure script missing at ${_CPYTHON_DIR}.\n"
            "Initialise the submodule: git submodule update --init contrib/cpython")
    endif()
    message(STATUS "cpython: python binary not found — will build from source")

    add_custom_command(
        OUTPUT "${_CPYTHON_DIR}/Makefile"
        COMMAND "${_CPYTHON_DIR}/configure" "--prefix=${_CPYTHON_DIR}/local" "CFLAGS=-fPIC"
        WORKING_DIRECTORY "${_CPYTHON_DIR}"
        COMMENT "Configuring CPython"
        VERBATIM)

    # Installed into its prefix as well: an interpreter embedded in another program
    # (the linker's) finds its stdlib only there, not in the build tree.
    add_custom_command(
        OUTPUT "${_CPYTHON_PYTHON}"
        COMMAND ${CMAKE_MAKE_PROGRAM}
        COMMAND ${CMAKE_MAKE_PROGRAM} altinstall
        COMMAND "${_CPYTHON_PYTHON}" -m ensurepip --upgrade
        COMMAND "${_CPYTHON_PYTHON}" -m pip install setuptools
        WORKING_DIRECTORY "${_CPYTHON_DIR}"
        DEPENDS "${_CPYTHON_DIR}/Makefile"
        COMMENT "Building CPython, installing it into local/ and bootstrapping pip"
        VERBATIM)

    add_custom_target(build-cpython ALL DEPENDS "${_CPYTHON_PYTHON}")
    set(_CPYTHON_DEP_TARGET build-cpython)
else()
    message(STATUS "cpython: using pre-built ${_CPYTHON_PYTHON}")
endif()
set(_CPYTHON_DEP_TARGET "${_CPYTHON_DEP_TARGET}" PARENT_SCOPE)

# ---------------------------------------------------------------------------
# liballocs + alaska (built from source when BUILD_LIBALLOCS / BUILD_ALASKA)
#
# These two subprojects have their own native build systems; CMake drives them
# through custom targets so a single `cmake --build` produces everything the
# tests need. Both targets invoke incremental builds, so re-running is cheap
# once the dependency is up to date.
#   * alaska    -> built via its own CMake preset matching ALASKA_OPT_TREE
#                  (tree alaska-<preset>), installed into
#                  ${ALASKA_OPT_DIR}/${ALASKA_OPT_TREE} (default contrib/alaska/opt).
#                  Uses the LLVM-16 toolchain beside it (llvm/, gllvm/); in the
#                  default dir it is fetched by alaska's tools/build_deps.sh when
#                  missing, another ALASKA_OPT_DIR must provide it already.
#   * liballocs -> built via autotools (configure --enable-lifetime-policies +
#                  make), producing contrib/liballocs/lib/liballocs_preload.so.
#                  Needs the opam switch that suits the CIL checked out in
#                  contrib/liballocs/contrib/cil (see OCAML_SWITCH).
# ---------------------------------------------------------------------------
set(ALASKA_BUILD_JOBS    2 CACHE STRING
    "Parallel jobs for the Alaska build (>2 can OOM the LLVM-heavy compile)")
set(LIBALLOCS_BUILD_JOBS 4 CACHE STRING
    "Parallel jobs for the liballocs make build")
# The two CILs liballocs has been built against want different compilers.
set(OCAML_SWITCH_GOBLINT_CIL "5.1.0")
set(OCAML_SWITCH_OLD_CIL     "4.14.2")
set(OCAML_SWITCH         "auto" CACHE STRING
    "opam switch activated for the liballocs build. 'auto' goes by the CIL in contrib/liballocs/contrib/cil: ${OCAML_SWITCH_GOBLINT_CIL} for Goblint CIL, ${OCAML_SWITCH_OLD_CIL} for Stephen Kell's CIL")
set(LIBALLOCS_CONFIGURE_FLAGS "--enable-lifetime-policies" CACHE STRING
    "Flags passed to liballocs ./configure on a fresh configure")

set(_RUNTIME_DEP_TARGETS "")

# Only for a configuration that uses Alaska: one without it (USE_ALASKA off) has
# no opt/ tree to build and should not need Alaska's toolchain to be there.
if(BUILD_ALASKA AND USE_ALASKA)
    # Each alaska preset <preset> installs into opt/alaska-<preset>, so the tree
    # the rest of the build compiles and runs against names the preset to build.
    if(NOT ALASKA_OPT_TREE MATCHES "^alaska-(.+)$")
        message(FATAL_ERROR
            "ALASKA_OPT_TREE '${ALASKA_OPT_TREE}' is not of the form alaska-<preset> "
            "(<preset> from ${ALASKA_DIR}/CMakePresets.json); cannot build it.")
    endif()
    set(_ALASKA_PRESET    "${CMAKE_MATCH_1}")
    set(_ALASKA_OPT       "${ALASKA_OPT_DIR}")
    set(_ALASKA_LLVM      "${_ALASKA_OPT}/llvm")
    set(_ALASKA_INSTALL   "${_ALASKA_OPT}/${ALASKA_OPT_TREE}")
    # The preset's own binary dir (build/<preset>) belongs to the bundled LLVM;
    # a tree for another LLVM is configured beside its opt dir instead, so the
    # two never reconfigure each other (an LLVM_DIR change needs a fresh cache).
    if(ALASKA_OPT_DIR STREQUAL "${ALASKA_DIR}/opt")
        set(_ALASKA_BINDIR "build/${_ALASKA_PRESET}")
    else()
        set(_ALASKA_BINDIR "${ALASKA_OPT_DIR}/build/${_ALASKA_PRESET}")
    endif()
    # Configure, build and install the preset, from a script so that the shell
    # logic survives CMake's argument escaping (as for liballocs below).
    #   PATH               exposes the bundled clang-16 and gclang to the sub-build.
    #   LLVM_RESOURCE_DIR  mirrors alaska's build.sh: clang needs its resource dir
    #                      on hand for some steps.
    #   ALASKA_ENABLE_LIBALLOCS builds libalaska's own liballocs allocator
    #       (runtime/rt/liballocs_allocator.c), against the liballocs built here
    #       (ALASKA_LIBALLOCS_PREFIX) and not the one Alaska pins: it answers
    #       liballocs' queries about Alaska's objects and keeps their lifetime
    #       policies. An Alaska without the option (its dev line) ignores both.
    #   ALASKA_LIBALLOCS_INSERT_RESERVE = sizeof(struct insert) (8). Reserves the
    #       trailing liballocs insert (type and lifetime-policy mask) in every
    #       Alaska object. The option implies it; Alaska's dev line needs it said.
    #   The preset's own values are forced on the command line: a preset's
    #       cacheVariables only seed a FRESH cache and are silently ignored when
    #       build/<preset>/CMakeCache.txt already exists, whereas a -D entry is
    #       re-applied every configure. Without this a stale cache kept
    #       CMAKE_INSTALL_PREFIX=/usr/local -- so `--target install` tried to write
    #       /usr/local/include/alaska.h and failed with EACCES -- and
    #       ALASKA_ENABLE_TESTING=ON, rebuilding the googletest suite on every
    #       downstream build.
    set(_ALASKA_BUILD_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/build_alaska.sh")
    file(WRITE "${_ALASKA_BUILD_SCRIPT}"
"#!/usr/bin/env bash
# Generated by CMake — configures, builds and installs alaska's ${_ALASKA_PRESET} preset.
set -e
cd \"${ALASKA_DIR}\"

# tools/build_deps.sh below only ever fills contrib/alaska/opt: another
# ALASKA_OPT_DIR (e.g. one whose llvm/ is an assertions build) brings its own.
if [ \"${_ALASKA_OPT}\" != \"${ALASKA_DIR}/opt\" ] &&
   { [ ! -x \"${_ALASKA_LLVM}/bin/clang\" ] || [ ! -x \"${_ALASKA_OPT}/gllvm/bin/gclang\" ]; }; then
    echo \"alaska: ALASKA_OPT_DIR ${_ALASKA_OPT} needs llvm/bin/clang and gllvm/bin/gclang (links will do)\" >&2
    exit 1
fi

# A fresh checkout has no toolchain yet. alaska's own tools/build_deps.sh (the
# first step of its build.sh) downloads the prebuilt LLVM 16 into opt/llvm and
# builds gclang into opt/gllvm, skipping whichever is already there. It does not
# stop on errors itself, so its output is kept and shown only if the toolchain
# is still missing afterwards. Once it is there, the downloads it leaves behind
# (the LLVM and Go archives and the Go toolchain, a few GB) are no longer needed.
if [ ! -x \"${_ALASKA_LLVM}/bin/clang\" ] || [ ! -x \"${_ALASKA_OPT}/gllvm/bin/gclang\" ]; then
    echo \"alaska: toolchain missing under ${_ALASKA_OPT}; fetching it with tools/build_deps.sh\"
    deps_log=\"$(mktemp)\"
    tools/build_deps.sh >\"$deps_log\" 2>&1 || true
    if [ ! -x \"${_ALASKA_LLVM}/bin/clang\" ] || [ ! -x \"${_ALASKA_OPT}/gllvm/bin/gclang\" ]; then
        cat \"$deps_log\"
        echo \"alaska: tools/build_deps.sh did not provide ${_ALASKA_LLVM}/bin/clang and ${_ALASKA_OPT}/gllvm/bin/gclang\" >&2
        rm -f \"$deps_log\"
        exit 1
    fi
    rm -f \"$deps_log\"
    rm -rf \"${_ALASKA_OPT}/llvm.tar.xz\" \"${_ALASKA_OPT}/go.tar.gz\" \"${_ALASKA_OPT}/go\"
fi

export PATH=\"${_ALASKA_LLVM}/bin:${_ALASKA_OPT}/gllvm/bin:$PATH\"
if [ -x \"${_ALASKA_LLVM}/bin/clang\" ]; then
    export LLVM_RESOURCE_DIR=\"$(\"${_ALASKA_LLVM}/bin/clang\" -print-resource-dir)\"
fi

# A build tree remembers the source directory it was configured from and cmake
# will not configure it from another, not even the same directory under another
# name: \"The source ... does not match the source ... used to generate cache\".
# Trees made while alaska was reached through a different checkout are in that
# state. Only the configuration is discarded; it is rebuilt from the preset and
# the -D entries below.
bindir=\"${_ALASKA_BINDIR}\"
if [ -f \"$bindir/CMakeCache.txt\" ]; then
    home=\"$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' \"$bindir/CMakeCache.txt\")\"
    if [ \"$home\" != \"${ALASKA_DIR}\" ]; then
        echo \"alaska: $bindir was configured from $home; configuring it again from ${ALASKA_DIR}\"
        rm -rf \"$bindir/CMakeCache.txt\" \"$bindir/CMakeFiles\"
    fi
fi

\"${CMAKE_COMMAND}\" --preset ${_ALASKA_PRESET} -S \"${ALASKA_DIR}\" -B \"$bindir\" \\
    \"-DLLVM_DIR=${_ALASKA_LLVM}/lib/cmake/llvm\" \\
    -DALASKA_ENABLE_LIBALLOCS=ON \\
    \"-DALASKA_LIBALLOCS_PREFIX=${LIBALLOCS_DIR}\" \\
    -DALASKA_LIBALLOCS_INSERT_RESERVE=8 \\
    \"-DCMAKE_INSTALL_PREFIX=${_ALASKA_INSTALL}\" \\
    -DALASKA_ENABLE_TESTING=OFF
\"${CMAKE_COMMAND}\" --build \"$bindir\" --target install -j ${ALASKA_BUILD_JOBS}
")
    add_custom_target(alaska ALL
        COMMAND bash "${_ALASKA_BUILD_SCRIPT}"
        WORKING_DIRECTORY "${ALASKA_DIR}"
        COMMENT "Building Alaska (${_ALASKA_PRESET} preset) -> ${_ALASKA_INSTALL}"
        USES_TERMINAL
        VERBATIM
    )
    list(APPEND _RUNTIME_DEP_TARGETS alaska)
endif()

if(BUILD_LIBALLOCS)
    # Full liballocs build sequence (per its README) — written to a script so the
    # multi-step shell logic survives CMake's argument escaping:
    #   make -C contrib   build the bundled deps (libsystrap, liballocstool, cil, …)
    #   ./autogen.sh      regenerate ./configure        (only if not yet generated)
    #   . contrib/env.sh  export LIBSYSTRAP_DIR/CIL_INSTALL/… for configure & make
    #   ./configure ...   with --enable-lifetime-policies (only if not yet configured)
    #   make              build liballocs itself
    # autogen/configure are skipped when already done, so re-runs are incremental.
    #
    # The opam switch is chosen when the script runs, not when CMake configures:
    # the cil submodule can be moved between the two CILs without a reconfigure.
    set(_LIBALLOCS_BUILD_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/build_liballocs.sh")
    file(WRITE "${_LIBALLOCS_BUILD_SCRIPT}"
"#!/usr/bin/env bash
# Generated by CMake — builds liballocs with the lifetime-policies configuration.
set -e
cd \"${LIBALLOCS_DIR}\"

# The opam switch follows the CIL in contrib/cil: Goblint CIL (a dune project
# with goblint-cil.opam) wants OCaml ${OCAML_SWITCH_GOBLINT_CIL}, Stephen Kell's older CIL wants ${OCAML_SWITCH_OLD_CIL}.
ocaml_switch='${OCAML_SWITCH}'
if [ \"$ocaml_switch\" = auto ]; then
    if [ -f contrib/cil/goblint-cil.opam ]; then
        ocaml_switch='${OCAML_SWITCH_GOBLINT_CIL}'
    else
        ocaml_switch='${OCAML_SWITCH_OLD_CIL}'
    fi
fi
# Without opam, build with whatever OCaml is on PATH. With opam, a switch that
# does not exist stops the build here, where the message names it.
if command -v opam >/dev/null 2>&1; then
    opam_env=\"$(opam env --switch=\"$ocaml_switch\" --set-switch)\"
    eval \"$opam_env\"
    echo \"liballocs: opam switch $ocaml_switch ($(ocamlfind ocamlopt -version))\"
fi

# Objects one OCaml compiled cannot be linked or loaded by another, and make
# sees nothing stale in them: after a change of switch, clear out the CIL passes
# and toolsub's cilpp so they are rebuilt (dune does the same for CIL itself).
# Only what the build below rebuilds: toolsub's dumpconstr, which liballocs'
# compiler wrapper runs, is a finished executable that no step here remakes.
cmx_magic=\"$(ocamlfind ocamlopt -config 2>/dev/null | sed -n 's/^cmx_magic_number: //p')\"
built_by_another_ocaml() {  # <dir>: does it hold a .cmx this compiler did not write?
    local cmx
    cmx=\"$(find \"$1\" -name '*.cmx' -print -quit 2>/dev/null)\"
    [ -n \"$cmx_magic\" ] && [ -n \"$cmx\" ] && [ \"$(head -c \${#cmx_magic} \"$cmx\")\" != \"$cmx_magic\" ]
}
if built_by_another_ocaml tools/lang/c; then
    echo \"liballocs: the CIL passes were built by another OCaml; removing them\"
    find tools/lang/c \\( -name '*.cm[ioxa]' -o -name '*.cmx[as]' \\) -delete
fi
if built_by_another_ocaml contrib/toolsub/cilpp; then
    # Their own clean targets. cilpp's executables go too, which make would
    # otherwise keep, the .cmx files they were linked from being intermediates
    # to it; and so does the wrapper's C stub they link, mkstemp_stubs.o, which
    # was compiled against the other OCaml's runtime headers.
    echo \"liballocs: toolsub's cilpp was built by another OCaml; rebuilding it\"
    make -C contrib/toolsub/cilpp clean
    make -C contrib/toolsub/wrapper clean
    # One job: cilpp, cilprint and cabsprint each compile cilpp_common.ml in
    # place, and built together they read each other's half-written .cmx
    # (\"Corrupted compilation unit description\").
    make -C contrib -j1 build-toolsub
fi

make -C contrib -j${LIBALLOCS_BUILD_JOBS}
[ -f configure ] || ./autogen.sh
. contrib/env.sh
[ -f config.status ] || ./configure ${LIBALLOCS_CONFIGURE_FLAGS}
make -j${LIBALLOCS_BUILD_JOBS}
")
    add_custom_target(liballocs ALL
        COMMAND bash "${_LIBALLOCS_BUILD_SCRIPT}"
        WORKING_DIRECTORY "${LIBALLOCS_DIR}"
        COMMENT "Building liballocs (make -C contrib + autogen + configure ${LIBALLOCS_CONFIGURE_FLAGS} + make) -> ${LIBALLOCS_DIR}/lib/liballocs_preload.so"
        USES_TERMINAL
        VERBATIM
    )
    list(APPEND _RUNTIME_DEP_TARGETS liballocs)
    # libalaska's liballocs allocator is compiled against liballocs' headers, some
    # of which its build generates.
    if(TARGET alaska)
        add_dependencies(alaska liballocs)
    endif()
endif()
set(_RUNTIME_DEP_TARGETS "${_RUNTIME_DEP_TARGETS}" PARENT_SCOPE)
