#!/bin/sh
# $1 = the regex linkpygen's stderr must match, $2 = the -o file; the rest is
# the linkpygen command line. The build must be refused: exit status 1, the
# diagnostic on stderr, and nothing at -o.
set -e
re=$1
out=$2
shift 2
rm -f "$out"
status=0
"$@" 2> err.txt || status=$?
cat err.txt
[ "$status" -eq 1 ]
grep -Eq "$re" err.txt
[ ! -e "$out" ]
printf 'prelink_rejected passed\n'
