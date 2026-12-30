#!/bin/sh
# $1 = linkpytypes, $2 = the C compiler, $3 = linkpy.h's directory, $4 = clang, or nothing.
# What linkpytypes reads from a module's header, which types are the same, and what it refuses.
set -e
tool=$1
cc=$2
include=$3
clang=$4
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

same 'restrict and const parameters' 'extern int f(const char *restrict s, const int n);' 'extern int f(const char *s, int n);'
between 'types behind restrict' 'extern int f(const char *restrict s);' 'extern int f(const struct in *restrict i);'
between 'types behind a restricted member' 'struct r { const char *restrict s; }; extern int f(struct r r);' 'struct r { struct in *restrict s; }; extern int f(struct r *r);'
between 'lengths of arrays' 'struct c { int n; char c[5]; }; extern int f(struct c c);' 'struct c { int n; char c[6]; }; extern int f(struct c c);'
if [ -n "$clang" ]; then
    for header in 'extern app f;' 'struct c { int n; char c[6]; }; extern struct c f(struct c c);' \
        'struct t { enum { E, T, U } kind; union { int n; struct out o; } u; }; struct s { enum { M = -200, P = 300 } a; enum { Q = 200, R = 3000000000 } b; }; extern int f(struct t t, struct s s, _Bool b, unsigned char c);' \
        'struct item { linkpy_str key; const struct in *value; }; struct all { const struct item *items; linkpy_dict_len len; }; extern int f(const struct all *a);'
    do
        by_cc=$(of_f "$header")
        by_clang=$(CC_IS=$clang of_f "$header")
        [ -n "$by_cc" ] && [ "$by_cc" = "$by_clang" ] || fail "clang: '$by_clang' is not '$by_cc'"
    done
    [ -n "$(CC_IS="$clang -std=c2x" of_f 'static_assert(sizeof(int) == 4); extern app f;')" ] || fail 'static_assert'
fi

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

methods='struct methods { int (*go)(int n); int (*delete)(void); int (*throw)(int n); };'
same 'a const struct of methods' "$methods extern const struct methods f;" "$methods extern struct methods f;"
same 'one by a typedef' "$methods typedef const struct methods m; m f;" "$methods extern struct methods f;"
same 'one defined where it is declared' "extern ${methods%;} f;" "$methods extern struct methods f;"
run "$methods extern struct methods f, g; enum { X, Y } other; struct { int n; };" --print
[ "$status" -eq 0 ] && [ "$(cut -f1 "$tmp/out" | tr '\n' ' ')" = 'f g ' ] || { cat "$tmp/out" "$tmp/err"; fail 'names of structs'; }

run 'extern app f; extern two g; extern int version; extern linkpy_object thing;' --print
[ "$status" -eq 0 ] && [ "$(cut -f1 "$tmp/out" | tr '\n' ' ')" = 'f g ' ] || { cat "$tmp/out" "$tmp/err"; fail 'names'; }
[ -s "$out" ] || fail 'no library'
# As headers are written: without extern, guarded, with attributes, macros and data.
run '#ifndef APP_H
#define APP_H
#define NAME(n) h##n
#ifdef __cplusplus
extern "C" {
#endif
#ifdef NOT_DEFINED
extern app gone;
#endif
struct forward;
typedef struct __attribute__((aligned(8))) { int a; } aligned;
static inline int inside(int a) { return a + 1; }
extern unsigned long version; extern const char *text; extern int table[4], more;
int f(int a) __attribute__((nonnull)); // extern app commented;
extern app g __attribute__((weak));
app NAME(1);
struct out
    i(struct in in);
extern app *j(int a);
extern app k, l;
#ifdef __cplusplus
}
#endif
#endif' --print
[ "$status" -eq 0 ] && [ "$(cut -f1 "$tmp/out" | sort | tr '\n' ' ')" = 'f g h1 i j k l ' ] || { cat "$tmp/out" "$tmp/err"; fail 'a written header'; }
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

pointer='is a pointer to a function; declare it with a typedef of the function'
refused 'a function pointer' 'extern int (*p)(void);' "^linkpytypes: p: $pointer"
refused 'one by its typedef' 'typedef int (*to)(int a); extern to p;' "^linkpytypes: p: $pointer"
pointer='is a pointer to a struct of methods; declare the struct'
refused 'a pointer to methods' "$methods extern struct methods *f;" "^linkpytypes: f: $pointer"
refused 'one by a typedef' "$methods typedef const struct methods *to; extern to f;" "^linkpytypes: f: $pointer"
refused 'a keyword of C++ as the tag' 'struct class { int (*go)(int n); }; extern struct class f;' "^linkpytypes: f: 'class' is a keyword in C++"
refused 'one that is returned' 'struct class { int (*go)(int n); }; struct class *f(void);' "^linkpytypes: f: returns a struct whose tag 'class' is a keyword in C++"
refused 'a function with a function' 'int (*f(int a))(int b);' "cannot read the declaration 'int (\*f(int a))(int b)'"
refused 'a type of its own kind' 'typedef int v4 __attribute__((vector_size(16))); struct v { v4 v; }; extern int f(struct v *v);' '^linkpytypes: f: '
refused 'variadic' 'typedef int v(int, ...); extern v f;' '^linkpytypes: f: is variadic'
refused 'a union' 'union u { int i; }; extern union u f(void);' '^linkpytypes: f: '
refused 'no names' 'typedef app other;' 'declares nothing'
refused 'not C' 'extern nothing f;' 'nothing'
"$tool" "$h" > /dev/null 2>&1 && fail 'no -o' || [ $? -eq 2 ] || fail 'usage'
cp "$h" "$tmp/app.h"
"$tool" "$tmp/app.h" -o "$out" 2> "$tmp/err" && fail 'not a .py.h' || [ $? -eq 2 ] || fail 'usage of a .h'
touch "$out"
rm "$h"
"$tool" "$h" -o "$out" 2> "$tmp/err" && fail 'no header' || [ $? -eq 1 ] || fail 'exit without a header'
[ ! -e "$out" ] || fail 'a library of a header that is gone'
[ -z "$(ls -A "$tmp/tmp")" ] || fail "left behind: $(ls -A "$tmp/tmp")"
echo ok
