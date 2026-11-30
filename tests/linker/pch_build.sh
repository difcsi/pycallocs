#!/bin/sh
# Runs a linkstub build command with GCC listing the headers it reads (-H; a
# precompiled one is marked '!') and failing on a precompiled header it cannot
# use, into $LINKPY_TEST_PCH_LOG. Used by check_linkstub_pch.sh.
exec sh -c "$* -H -Werror=invalid-pch" 2>> "$LINKPY_TEST_PCH_LOG"
