#!/bin/bash
# gdbwrap.sh GDBSCRIPT prog args...: run prog under gdb with the loader
# variables (LD_PRELOAD, LD_AUDIT, LD_LIBRARY_PATH, GLIBC_TUNABLES) given only
# to the inferior, not to gdb itself.
script=$1; shift
ex=()
for v in LD_PRELOAD LD_AUDIT LD_LIBRARY_PATH GLIBC_TUNABLES; do
  if [ -n "${!v+x}" ]; then ex+=(-ex "set environment $v=${!v}"); unset $v; fi
done
exec gdb -q -batch "${ex[@]}" -x "$script" --args "$@"
