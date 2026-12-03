#!/bin/bash
# perfwrap.sh PERF-SUBCOMMAND-ARGS... -- prog args...: run perf with the loader
# variables (LD_PRELOAD, LD_AUDIT, LD_LIBRARY_PATH, GLIBC_TUNABLES) passed only
# to the profiled program (through env), not to perf.
pargs=()
while [ $# -gt 0 ] && [ "$1" != "--" ]; do pargs+=("$1"); shift; done
[ $# -gt 0 ] || { echo "perfwrap.sh: missing -- before the program" >&2; exit 2; }
shift
envs=()
for v in LD_PRELOAD LD_AUDIT LD_LIBRARY_PATH GLIBC_TUNABLES; do
  if [ -n "${!v+x}" ]; then envs+=("$v=${!v}"); unset $v; fi
done
exec ${PERF:-perf} "${pargs[@]}" -- env "${envs[@]}" "$@"
