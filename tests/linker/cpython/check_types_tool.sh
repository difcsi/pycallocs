#!/bin/sh
# $1 = linkpytypes, $2 = the C compiler, $3 = linkpy.h's directory. What linkpytypes reads
# from a module's header, which types are the same, and what it refuses.
set -e
tool=$1
cc=$2
include=$3
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/a dir" "$tmp/more types" "$tmp/tmp"
export TMPDIR="$tmp/tmp"
h="$tmp/a dir/app.py.h"
out="$tmp/a dir/app.py-types.so"

base='struct deep { int a; int b; }; enum e { A, B };
struct in { char *s; enum e k; struct deep d; }; struct out { int n; };'
types() { # the text of types.h
    printf '%s\n' '#include <stddef.h>' '#include "linkpy.h"' "$1" 'typedef struct out app(struct in i);' \
        'typedef int two(int a, long b);' > "$tmp/more types/types.h"
}
status=0
run() { # the header's text, more arguments
    printf '#include "types.h"\n%s\n' "$1" > "$h"
    shift
    status=0
    CC=${CC_IS:-$cc} "$tool" -I "$tmp/more types" -I "$include" "$h" -o "$out" "$@" > "$tmp/out" 2> "$tmp/err" || status=$?
}
of_f() { # the header's text: f's description
    run "$1" --print
    [ "$status" -eq 0 ] || { echo "exit $status for: $1" >&2; cat "$tmp/err" >&2; exit 1; }
    sed -n 's/^f	//p' "$tmp/out"
}
fail() { echo "$*"; exit 1; }
same() { # case, header, header
    a=$(of_f "$2"); b=$(of_f "$3")
    [ -n "$a" ] && [ "$a" = "$b" ] || fail "$1: '$a' is not '$b'"
}
differs() { # case, sed command for the base types
    types "$base"; a=$(of_f 'extern app f;')
    changed=$(printf '%s\n' "$base" | sed "$2")
    [ "$changed" != "$base" ] || fail "$1: changes nothing"
    types "$changed"; b=$(of_f 'extern app f;')
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" != "$b" ] || fail "$1: both are '$a'"
    types "$base"
}
between() { # case, header, header: different
    a=$(of_f "$2"); b=$(of_f "$3")
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" != "$b" ] || fail "$1: both are '$a'"
}
refused() { # case, header, message
    run "$2"
    [ "$status" -eq 1 ] || fail "$1: exit $status"
    grep -q "$3" "$tmp/err" || { cat "$tmp/err"; fail "$1: another message"; }
    [ ! -e "$out" ] || fail "$1: a library is left"
}

types "$base"
same 'both forms' 'extern app f;' 'extern struct out f(struct in other);'
same 'a typedef of another name' 'typedef struct out app2(struct in); extern app2 f;' 'extern app f;'
same 'a typedef of a typedef' 'typedef app app3; extern app3 f;' 'extern app f;'
same 'names of numbers' 'extern int f(unsigned long n);' 'extern int f(size_t n);'
same 'comments and lines' 'extern /* a */ app
    f; // b' 'extern app f;'
signed=$(of_f 'extern app f;')
unsigned=$(CC_IS="$cc -funsigned-char" of_f 'extern app f;')
[ "$signed" = "$unsigned" ] || fail "char: '$signed' is not '$unsigned'"

differs "a member's name" 's/int n;/int m;/'
differs 'the order of members' 's/int a; int b;/int b; int a;/'
differs "an enumerator's value" 's/B }/B = 2 }/'
differs "an enumerator's name" 's/B }/C }/'
differs 'a type' 's/int n;/long n;/'
differs 'a sign' 's/int n;/unsigned n;/'
differs 'const' 's/char \*s/const char *s/'
differs 'a tag' 's/struct deep/struct deeper/g'
between 'linkpy text' 'extern int f(const linkpy_latin1 *s, linkpy_len n);' 'extern int f(const linkpy_utf8 *s, linkpy_len n);'
item='struct item { linkpy_str key; linkpy_str value; };'
between 'a list and a dict' "$item struct all { struct item *items; size_t len; }; extern int f(struct all a);" \
    "$item struct all { struct item *items; linkpy_dict_len len; }; extern int f(struct all a);"
between 'a pointer' 'extern struct out f(struct in i);' 'extern struct out f(struct in *i);'
between 'signed char' 'struct c { char c[4]; }; extern int f(struct c c);' 'struct c { signed char c[4]; }; extern int f(struct c c);'

run 'extern app f; extern two g; extern int version; extern linkpy_object thing;' --print
[ "$status" -eq 0 ] && [ "$(cut -f1 "$tmp/out" | tr '\n' ' ')" = 'f g ' ] || { cat "$tmp/out" "$tmp/err"; fail 'names'; }
[ -s "$out" ] || fail 'no library'
printf 'extern int elsewhere(int a);\n' > "$tmp/more types/other.py.h"
run '#include "other.py.h"
extern app f;' --print
[ "$(cut -f1 "$tmp/out")" = f ] || fail "names of an included header: $(cat "$tmp/out" "$tmp/err")"

# A struct that points to itself, in both places it can be met first.
types 'struct in { struct in *next; int n; }; struct out { int n; };'
of_f 'extern app f;' > /dev/null
types "$base"

# The old library is replaced, not written to.
run 'extern app f;'
exec 3< "$out"
before=$(cksum < "$out")
run 'extern app f; extern two g;'
[ "$status" -eq 0 ] && [ "$(cksum < "$out")" != "$before" ] && [ "$(cksum <&3)" = "$before" ] || fail 'the open library changed'
exec 3<&-

refused 'a function pointer' 'extern int (*p)(void);' "cannot read the declaration 'extern int (\*p)(void)'"
refused 'two names' 'extern app f, g;' "cannot read the declaration 'extern app f, g'"
refused 'variadic' 'typedef int v(int, ...); extern v f;' '^linkpytypes: f: is variadic'
refused 'a union' 'union u { int i; }; extern union u f(void);' '^linkpytypes: f: '
refused 'no names' 'typedef app other;' 'declares nothing'
refused 'not C' 'extern nothing f;' 'nothing'
"$tool" "$h" > /dev/null 2>&1 && fail 'no -o' || [ $? -eq 2 ] || fail 'usage'
cp "$h" "$tmp/app.h"
"$tool" "$tmp/app.h" -o "$out" 2> "$tmp/err" && fail 'not a .py.h' || [ $? -eq 2 ] || fail 'usage of a .h'
[ -z "$(ls -A "$tmp/tmp")" ] || fail "left behind: $(ls -A "$tmp/tmp")"
echo ok
