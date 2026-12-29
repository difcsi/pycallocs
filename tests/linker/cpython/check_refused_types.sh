#!/bin/sh
# $1 = pystubgen, $2 = linkpygen, $3 = the Python template, $4 = the C compiler,
# $5 = a Lua host template. Which tagged structs and unions a stub header may
# use: the refused ones exit 1 with a reason, before anything is compiled.
set -e
stubgen=$1
gen=$2
template=$3
cc=$4
host_template=$5
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

run() { # header, extra linkpygen arguments
    header=$1
    shift
    rm -rf "$tmp/inc" "$tmp/gen" "$tmp/out"
    mkdir "$tmp/inc" "$tmp/gen" "$tmp/out"
    printf '%s\n' "$header" > "$tmp/inc/m.py.h"
    "$stubgen" "$tmp/inc/" "$tmp/gen/"
    "$cc" -g -O0 -fPIC -shared -I "$tmp/inc" -o "$tmp/init.so" "$tmp/gen/m.py.c"
    status=0
    "$gen" --callee python --init "$tmp/init.so" --template "$template" --no-check \
        --build-cmd "touch liblinkstub.so #" -o "$tmp/out/libinit.so" "$@" 2> "$tmp/err" || status=$?
}
refused() { # case, header, reason (a basic regex), extra arguments
    name=$1
    reason=$3
    header=$2
    shift 3
    run "$header" "$@"
    printf '%s: exit status %s\n' "$name" "$status"
    cat "$tmp/err"
    [ "$status" -eq 1 ]
    grep -q "^linkpy: ERROR: m\.f: $reason" "$tmp/err"
}
accepted() { # case, header, extra arguments
    name=$1
    shift
    run "$@"
    printf '%s: exit status %s\n' "$name" "$status"
    cat "$tmp/err"
    [ "$status" -eq 0 ]
}
tagged() { # enumerators, arms
    printf 'struct s { enum { %s } kind; union { %s } u; };' "$1" "$2"
}
f='extern struct s f(int a);'
only='a union can only be in a tagged struct that is returned'

refused too_few_tags "$(tagged 'E, A' 'int i; double d;') $f" \
    "return type 'struct s': its tag has 2 values for 2 arms; it needs 3 (error, then one per arm) or 4 (and no value)"
refused tag_gap "$(tagged 'E, A = 2' 'int i;') $f" \
    "return type 'struct s': its tag's values must be 0, 1, 2, \.\.\. in order"
refused bad_arm "$(tagged 'E, A' 'int *p;') $f" \
    "return type 'struct s': arm 'p' of type 'int \*' takes no Python value"
refused same_kind "$(tagged 'E, A, B' 'int i; long l;') $f" \
    "return type 'struct s': arms 'i' and 'l' both take a Python int"
refused no_end "$(tagged 'E, A' 'int (*next)(void);') $f" \
    "return type 'struct s': arm 'next' takes no parameters, so it must return a tagged struct with a no-value tag"
refused parameter "$(tagged 'E, A' 'int i;') extern int f(struct s a);" \
    "parameter 'a' has a union in it; $only"
refused fn_parameter "struct v { union { int i; float f; } u; }; $(tagged 'E, A' 'int (*g)(struct v x);') $f" \
    "return type 'struct s': parameter 1 of arm 'g' has a union in it"
refused fn_return "struct v { union { int i; float f; } u; }; $(tagged 'E, A' 'struct v (*g)(int x);') $f" \
    "return type 'struct s': arm 'g' returns 'struct v', which has a union in it"
refused fn_pointer_return "$(tagged 'E, A' 'char *(*g)(int x);') $f" \
    "return type 'struct s': arm 'g' returns a pointer, 'char \*'"
refused unprototyped "$(tagged 'E, A' 'int (*g)();') $f" \
    "return type 'struct s': arm 'g' is variadic or has no prototype; no parameters is (void)"
refused unnamed_fn_return "$(tagged 'E, A' "struct { enum { F, G, H } kind; union { int i; } u; } (*g)(void);") $f" \
    "return type 'struct s': arm 'g' returns an unnamed struct; give it a name"
refused unnamed_fn_parameter "typedef struct { int x; } pt; $(tagged 'E, A' 'int (*g)(pt p);') $f" \
    "return type 'struct s': parameter 1 of arm 'g' is an unnamed struct; give it a name"
refused bit_field "struct s { enum { E, A } kind : 8; union { unsigned char c; } u; }; $f" \
    "return type 'struct s': 'kind' is a bit-field"
refused packed "struct __attribute__((packed)) s { enum { E, A } kind; union { long l; } u; }; $f" \
    "return type 'struct s': its layout is not C's default one (is it packed or aligned?)"
refused aligned_arm "$(tagged 'E, A' 'long l __attribute__((aligned(32)));') $f" \
    "return type 'struct s': its layout is not C's default one (is it packed or aligned?)"
refused nested "$(tagged 'E, A' 'int i;') struct o { int status; struct s body; }; extern struct o f(int a);" \
    "return type 'struct o' has a union in it; $only"
refused bare_union "union b { int i; float f; }; extern union b f(int a);" \
    "return type 'union b' has a union in it; $only"
refused host "$(tagged 'E, A' 'int i;') $f" \
    "return type 'struct s': tagged structs are only supported from Python to C" \
    --host lua --host-template "$host_template"

accepted pointer_to_union "struct o { union { int i; float f; } u; }; extern int f(struct o *p);"
accepted recursive "struct s { enum { E, A, N } kind; union { struct s (*next)(void); } u; }; $f"
accepted spelling "struct c { enum { C0, C1, C2 } kind; union { struct { unsigned char *data; unsigned long len; } data; } u; };
typedef struct c (*next_fn)(void); typedef _Bool flag;
$(tagged 'E, A = 1, B, N' 'struct { const unsigned char *data; unsigned long len; } body; next_fn next;') $f
typedef struct { enum { T0, T1 } kind; union { flag b; } u; } anon; extern anon g(int a);" \
    --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has() {
    case $source in
    *"$1"*) ;;
    *) printf 'not in the source: %s\n' "$1"; exit 1 ;;
    esac
}
has 'struct s { enum : unsigned int { e0 = 0, e1 = 1, e2 = 2, e3 = 3 } kind; union { struct { unsigned char *data; long unsigned int len; } body; struct c (*next)(void); } u; };'
has 'struct c { enum : unsigned int { e0 = 0, e1 = 1, e2 = 2 } kind; union { struct { unsigned char *data; long unsigned int len; } data; } u; };'
has 'struct anon { enum : unsigned int { e0 = 0, e1 = 1 } kind; union { bool b; } u; };'
has 'extern "C" anon g(int a)'
echo "refused_types: ok"
