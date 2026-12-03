#!/bin/sh
# $1 = the case, $2 = linkpygen, $3 = the simple_divide stub library,
# $4 = the Python template, $5 = the linkstub build command.
# Cases that get as far as building run --no-check: the check is
# check_prelink_missing_function.sh's.
#   no_dwarf         a stub library without DWARF has no stub functions to
#                    build: exit 1, and nothing written at -o.
#   compile_failure  a failed compile leaves no file at -o, not even the one
#                    that was there before.
#   usage_error      a usage error is exit 2 with its message, and leaves no
#                    file at -o.
#   output_is_input -o naming the --init library is a usage error (exit 2) that
#                    leaves the stub library alone.
#   no_template      a missing --template: exit 1 with a message, nothing at -o.
#   no_init          a missing --init file: exit 1 with a message, nothing at -o.
#   keep_source      --keep-source writes the generated source.
#   workdir_clean    the work directory under TMPDIR is gone afterwards.
#   output_space     an output directory with a space in its name; the
#                    library carries the init library's soname.
set -e
case=$1
gen=$2
init=$3
template=$4
cmd=$5
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
status=0
case $case in
no_dwarf)
    cp "$init" "$tmp/stripped.so"
    strip --strip-debug "$tmp/stripped.so"
    "$gen" --callee python --init "$tmp/stripped.so" --template "$template" \
        --build-cmd "$cmd" -o "$tmp/libinit.so" 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
    [ "$status" -eq 1 ]
    grep -q "^linkpy: ERROR: no stub functions in the DWARF of " "$tmp/err"
    [ ! -e "$tmp/libinit.so" ]
    ;;
compile_failure)
    printf 'stale\n' > "$tmp/libinit.so"
    "$gen" --callee python --init "$init" --template "$template" \
        --build-cmd false --no-check -o "$tmp/libinit.so" 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
    [ "$status" -eq 1 ]
    [ ! -e "$tmp/libinit.so" ]
    ;;
usage_error)
    printf 'stale\n' > "$tmp/libinit.so"
    "$gen" --callee python --init "$init" --template "$template" \
        --build-cmd "$cmd" --host fortran -o "$tmp/libinit.so" 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
    [ "$status" -eq 2 ]
    grep -q '^linkpygen: --host must be c, python or lua' "$tmp/err"
    [ ! -e "$tmp/libinit.so" ]
    ;;
output_is_input)
    cp "$init" "$tmp/libinit.so"
    "$gen" --callee python --init "$tmp/libinit.so" --template "$template" \
        --build-cmd "$cmd" --no-check -o "$tmp/libinit.so" 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
    [ "$status" -eq 2 ]
    grep -q '^linkpygen: -o .* is the --init library ' "$tmp/err"
    cmp "$init" "$tmp/libinit.so"
    ;;
no_template)
    "$gen" --callee python --init "$init" --template "$tmp/nope.cpp" \
        --build-cmd "$cmd" --no-check -o "$tmp/libinit.so" 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
    [ "$status" -eq 1 ]
    grep -q '^linkpy: ERROR: cannot read the template ' "$tmp/err"
    [ ! -e "$tmp/libinit.so" ]
    ;;
no_init)
    "$gen" --callee python --init "$tmp/nope.so" --template "$template" \
        --build-cmd "$cmd" --no-check -o "$tmp/libinit.so" 2> "$tmp/err" || status=$?
    cat "$tmp/err"
    printf 'exit status: %s\n' "$status"
    [ "$status" -eq 1 ]
    grep -q '^linkpy: ERROR: cannot read the stub library ' "$tmp/err"
    [ ! -e "$tmp/libinit.so" ]
    ;;
keep_source)
    "$gen" --callee python --init "$init" --template "$template" \
        --build-cmd "$cmd" -o "$tmp/libinit.so" --no-check --keep-source "$tmp/kept.cpp"
    grep -q 'LINKPY_INIT_LIB_DIR' "$tmp/kept.cpp"
    ;;
workdir_clean)
    mkdir "$tmp/t"
    TMPDIR="$tmp/t" "$gen" --callee python --init "$init" --template "$template" \
        --build-cmd "$cmd" -o "$tmp/libinit.so" --no-check
    [ -z "$(ls -A "$tmp/t")" ]
    ;;
output_space)
    mkdir "$tmp/a b"
    "$gen" --callee python --init "$init" --template "$template" \
        --build-cmd "$cmd" -o "$tmp/a b/libinit.so" --no-check
    readelf -d "$tmp/a b/libinit.so" | grep -q 'Library soname: \[libinit\.so\]'
    ;;
*)
    printf 'unknown case %s\n' "$case"
    exit 2
    ;;
esac
printf '%s passed\n' "$case"
