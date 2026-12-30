#!/bin/sh
# $1 = pystubgen, $2 = linkpygen, $3 = the Python template, $4 = the C compiler,
# $5 = a Lua host template, $6 = linkpy.h's directory, $7 = the linkstub's build command. Which tagged structs,
# unions and functions a stub header may use: the refused ones exit 1 with a
# reason, before anything is compiled.
set -e
stubgen=$1
gen=$2
template=$3
cc=$4
host_template=$5
include=$6
build=$7
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

second=     # another header, n.py.h
module=m
run() { # header, extra linkpygen arguments
    header=$1
    shift
    rm -rf "$tmp/inc" "$tmp/gen" "$tmp/out"
    mkdir "$tmp/inc" "$tmp/gen" "$tmp/out"
    printf '%s\n' "$header" > "$tmp/inc/$module.py.h"
    [ -z "$second" ] || printf '%s\n' "$second" > "$tmp/inc/n.py.h"
    "$stubgen" "$tmp/inc/" "$tmp/gen/"
    "$cc" -g -O0 -fPIC -shared -I "$tmp/inc" -I "$include" -o "$tmp/init.so" "$tmp"/gen/*.py.c
    status=0
    "$gen" --callee python --init "$tmp/init.so" --template "$template" --no-check \
        --build-cmd "touch liblinkstub.so #" -o "$tmp/out/libinit.so" "$@" 2> "$tmp/err" || status=$?
}
of='m\.f'     # what a refusal is about
refused() { # case, header, reason (a basic regex), extra arguments
    name=$1
    reason=$3
    header=$2
    shift 3
    run "$header" "$@"
    printf '%s: exit status %s\n' "$name" "$status"
    cat "$tmp/err"
    [ "$status" -eq 1 ]
    grep -q "^linkpy: ERROR: $of: $reason" "$tmp/err"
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
compiled() { # case, header: accepted, and its linkstub compiles
    accepted "$@" --keep-source "$tmp/stub.cpp"
    (cd "$tmp/out" && cp ../stub.cpp linkstub.cpp && sh -c "$build") || { echo "$1: does not compile"; exit 1; }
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
refused const_and_copy "$(tagged 'E, A, B' 'struct { const unsigned char *data; unsigned long len; } own; struct { unsigned char *data; unsigned long len; } copy;') $f" \
    "return type 'struct s': arms 'own' and 'copy' both take a Python bytes"
utf8_arm='struct { const linkpy_utf8 *data; unsigned long len; } wide;'
refused two_texts "#include \"linkpy.h\"
$(tagged 'E, A, B' "linkpy_str latin; $utf8_arm") $f" "return type 'struct s': arms 'latin' and 'wide' both take a Python str"
refused two_utf8 "#include \"linkpy.h\"
$(tagged 'E, A, B' "$utf8_arm struct { linkpy_utf8 *data; unsigned long len; } copy;") $f" "return type 'struct s': arms 'wide' and 'copy' both take a Python str"
refused no_end "$(tagged 'E, A' 'int (*next)(void);') $f" \
    "return type 'struct s': arm 'next' takes no parameters, so it must return a tagged struct with a no-value tag"
refused fn_parameter "struct v { union { int i; float f; } u; }; $(tagged 'E, A' 'int (*g)(struct v x);') $f" \
    "return type 'struct s': parameter 1 of arm 'g': a union outside a tagged struct cannot be passed to Python (member 'u')"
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
has 'struct s { enum : unsigned int { e0 = 0, e1 = 1, e2 = 2, e3 = 3 } kind; union { struct { const unsigned char *data; long unsigned int len; } body; struct c (*next)(void); } u; };'
has 'struct c { enum : unsigned int { e0 = 0, e1 = 1, e2 = 2 } kind; union { struct { unsigned char *data; long unsigned int len; } data; } u; };'
has 'struct anon { enum : unsigned int { e0 = 0, e1 = 1 } kind; union { bool b; } u; };'
has 'extern "C" anon g(int a)'
bound() { # a function pointer named fn
    printf 'struct cb { %s; void *self; }; extern int f(int a, struct cb c);' "$1"
}
refused bare_function "typedef void (*fn)(int x); extern int f(int a, fn c);" \
    "parameter 'c': is a function pointer; pass a struct of it and its void \*self"
refused no_self "$(bound 'void (*fn)(int x)')" \
    "parameter 'c': its function does not take void \*self first"
refused extra_member "struct cb { void (*fn)(void *s); void *self; int x; }; extern int f(int a, struct cb c);" \
    "parameter 'c': has a function pointer but is not just functions and their void \*self"
refused unnamed_bound "typedef struct { void (*fn)(void *s); void *self; } cb; extern int f(int a, cb c);" \
    "parameter 'c': is an unnamed struct; give it a name"
refused variadic "$(bound 'void (*fn)(void *s, ...)')" \
    "parameter 'c': its function is variadic or has no prototype"
refused pointer_argument "$(bound 'void (*fn)(void *s, int *p)')" \
    "parameter 'c': argument 1 of its function, 'int \*': takes no Python value"
refused writable_text "$(bound 'void (*fn)(void *s, char *p)')" \
    "parameter 'c': argument 1 of its function, 'char \*': takes no Python value"
refused member_argument "struct in { int *p; }; $(bound 'void (*fn)(void *s, struct in i)')" \
    "parameter 'c': argument 1 of its function, 'struct in': takes no Python value (member 'p')"
refused item_argument "struct in { int i; void *p; }; struct ins { const struct in *items; long len; }; $(bound 'void (*fn)(void *s, int n, struct ins i)')" \
    "parameter 'c': argument 2 of its function, 'struct ins': takes no Python value (member 'items.p')"
refused packed_argument "struct __attribute__((packed)) in { char c; long l; }; $(bound 'void (*fn)(void *s, struct in i)')" \
    "parameter 'c': argument 1 of its function, 'struct in': its layout is not C's default one (is it packed or aligned?)"
refused bit_argument "struct in { int b : 3; }; $(bound 'void (*fn)(void *s, struct in i)')" \
    "parameter 'c': argument 1 of its function, 'struct in': 'b' is a bit-field"
refused pointer_result "$(bound 'int *(*fn)(void *s)')" \
    "parameter 'c': its function returns 'int \*': 'int \*' cannot be passed to Python"
refused member_result "struct r { int i; void *p; }; $(bound 'struct r (*fn)(void *s)')" \
    "parameter 'c': its function returns 'struct r': 'void \*' cannot be passed to Python (member 'p')"
refused nested_result "struct w { void (*fn)(void *s, int *p); void *self; }; $(bound 'struct w (*fn)(void *s)')" \
    "parameter 'c': its function returns 'struct w': argument 1 of its function, 'int \*': takes no Python value"
refused bound_return "struct cb { void (*fn)(void *s); void *self; }; extern struct cb f(int a);" \
    "return type 'struct cb': a function can only be returned in a tagged struct"
refused bound_host "$(bound 'void (*fn)(void *s)')" \
    "parameter 'c': 'struct cb' is only passed from C to Python" \
    --host lua --host-template "$host_template"

refused latin1_pointer '#include "linkpy.h"
extern int f(int a, const linkpy_latin1 *c);' "parameter 'c': 'const linkpy_latin1 \*' cannot be passed to Python"
accepted object_parameter '#include "linkpy.h"
extern int f(int a, linkpy_object c);'
accepted object_given_back "#include \"linkpy.h\"
$(bound 'linkpy_object (*fn)(void *s, linkpy_object o)')"
refused tuple_pointer "struct t { void *_0; int _1; }; extern int f(int a, struct t c);" \
    "parameter 'c': 'void \*' cannot be passed to Python (member '_0')"
refused tuple_function "struct t { void (*_0)(void *s); void *_1; }; extern int f(int a, struct t c);" \
    "parameter 'c': is a function pointer; pass a struct of it and its void \*self (member '_0')"
refused object_return '#include "linkpy.h"
struct o { int x; linkpy_object c; }; extern struct o f(int a);' "return type 'struct o': the types of linkpy.h cannot be returned to C"

text='#include <stddef.h>
#include "linkpy.h"
struct text { const linkpy_latin1 *data; size_t len; };'
refused dict_item "$text struct item { struct text name; int value; };
struct d { const struct item *items; linkpy_dict_len len; }; extern int f(int a, struct d c);" \
    "parameter 'c': the items of a dict must be structs of key and value (member 'items')"
refused dict_argument "$text struct item { struct text key; int value; };
struct d { const struct item *items; linkpy_dict_len len; }; $(bound 'void (*fn)(void *s, struct d d)')" \
    "parameter 'c': argument 1 of its function, 'struct d': takes no Python value (member 'len')"
refused dict_len_alone "$text extern int f(int a, linkpy_dict_len c);" \
    "parameter 'c': linkpy_dict_len is only for the length of a dict"
refused list_of_pointers "struct in { void *p; }; struct ins { const struct in *items; long len; }; extern int f(int a, struct ins c);" \
    "parameter 'c': 'void \*' cannot be passed to Python (member 'items.p')"
refused list_of_unknown "struct in; struct ins { const struct in *items; long len; }; extern int f(int a, struct ins c);" \
    "parameter 'c': 'struct in' cannot be passed to Python (member 'items')"
refused tagged_arm "$(tagged 'E, A' 'void *p;') extern int f(int a, struct s c);" \
    "parameter 'c': 'void \*' cannot be passed to Python (member 'u.p')"
refused tagged_numbering "$(tagged 'E, A = 2' 'int i;') extern int f(int a, struct s c);" \
    "parameter 'c': its tag's values must be 0, 1, 2, \.\.\. in order"
refused plain_union "struct o { union { int i; float f; } u; }; extern int f(int a, struct o c);" \
    "parameter 'c': a union outside a tagged struct cannot be passed to Python (member 'u')"
refused object_variadic "struct o { int (*e)(void *s); int (*g)(void *s, ...); void *self; }; extern int f(int a, struct o c);" \
    "parameter 'c': function 'g' is variadic or has no prototype"
refused object_no_self "struct o { int (*e)(void *s); int (*g)(int x); void *self; }; extern int f(int a, struct o c);" \
    "parameter 'c': function 'g' does not take void \*self first"
refused object_loose "struct o { int (*e)(void *s); int n; int (*g)(void *s); void *self; }; extern int f(int a, struct o c);" \
    "parameter 'c': has a function pointer but is not just functions and their void \*self"
accepted python_object '#include "linkpy.h"
struct in { linkpy_object o; }; struct ins { const struct in *items; long len; }; extern int f(int a, struct ins c);'
refused packed_item "struct __attribute__((packed)) in { char c; long l; }; struct ins { const struct in *items; long len; }; extern int f(int a, struct ins c);" \
    "parameter 'c': its layout is not C's default one (is it packed or aligned?) (member 'items')"
refused values_host "$text extern int f(int a, struct text c);" \
    "parameter 'c': 'struct text' is only passed from C to Python" \
    --host lua --host-template "$host_template"

accepted proxy_parameter "struct point { int x; }; extern int f(int a, struct point *c);"
accepted loose_pointer "struct o { void *p; int n; }; extern int f(int a, struct o c);"
accepted counted_text "struct o { const char *s; int n; }; extern int f(int a, struct o c);"
accepted tagged_parameter "$(tagged 'E, A, B' 'int i; long l;') extern int f(int a, struct s c);"
accepted nested_function "struct cb { void (*fn)(void *s); void *self; }; struct o { int x; struct cb c; }; extern int f(int a, struct o c);"
accepted arm_parameter "struct cb { void (*fn)(void *s); void *self; }; $(tagged 'E, A' 'int (*g)(struct cb x);') $f"
accepted text_parameter "$text extern int f(int a, struct text c);"
accepted tagged_result "$(tagged 'E, A' 'int i;') $(bound 'struct s (*fn)(void *s)')"

accepted bound_itself "struct cb { struct cb (*fn)(void *s); void *self; }; extern int f(int a, struct cb c);"
accepted bound_spelling '#include <stddef.h>
#include "linkpy.h"
enum color { RED, BLUE };
struct wsgi_str     { const linkpy_latin1 *data; size_t len; };
struct wsgi_header  { struct wsgi_str name; struct wsgi_str value; };
struct wsgi_headers { const struct wsgi_header *items; size_t len; };
typedef unsigned char byte;
struct wsgi_bytes   { const byte *const data; const size_t len; };
struct node;
struct nodes { const struct node *items; size_t len; };
struct node { enum color c; const struct nodes children; };
struct wsgi_write { void (*fn)(void *self, struct wsgi_bytes data); void *self; };
struct wsgi_start_response {
    struct wsgi_write (*fn)(void *self, struct wsgi_str status, struct wsgi_headers headers, linkpy_object exc_info);
    void *self;
};
struct every {
    const char *(*fn)(void *self, int i, unsigned char u, double d, float g, _Bool b, enum color c, const char *s,
                      struct wsgi_bytes bytes, struct node n, linkpy_object last);
    void *self;
};
extern int f(int req, struct wsgi_start_response start_response, struct every every);' \
    --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has '#include <pyobject.hpp>'
has 'struct wsgi_str { const linkpy::py::latin1 *data; long unsigned int len; };'
has 'struct wsgi_header { struct wsgi_str name; struct wsgi_str value; };'
has 'struct wsgi_headers { const struct wsgi_header *items; long unsigned int len; };'
has 'struct wsgi_bytes { const unsigned char *data; long unsigned int len; };'
has 'struct wsgi_write { void (*fn)(void *, struct wsgi_bytes); void *self; };'
has 'struct wsgi_start_response { struct wsgi_write (*fn)(void *, struct wsgi_str, struct wsgi_headers, struct linkpy_object *); void *self; };'
has 'struct node { enum : unsigned int { } c; struct nodes children; };'
has 'struct every { const char *(*fn)(void *, int, unsigned char, double, float, bool, unsigned int, const char *, struct wsgi_bytes, struct node, struct linkpy_object *); void *self; };'
case $source in *linkpy_raise*) echo "linkpy_raise taken for a Python function"; exit 1 ;; esac
accepted environ_spelling '#include <stddef.h>
#include <sys/types.h>
#include "linkpy.h"
struct wsgi_str  { const linkpy_latin1 *data; size_t len; };
struct wsgi_data { unsigned char *data; size_t len; };
struct wsgi_lines { struct wsgi_data *items; size_t len; };
struct wsgi_line { enum { L0, L1, L2 } kind; union { struct wsgi_data data; } u; };
struct wsgi_input {
    struct wsgi_data  (*read)(void *self, const ssize_t *size);
    struct wsgi_lines (*readlines)(void *self, linkpy_object hint);
    struct wsgi_line  (*next)(void *self);
    void *self;
};
struct environ_item {
    struct wsgi_str key;
    struct { enum { V0, V1, V2 } kind; union { struct wsgi_str str; struct wsgi_input input; } u; } value;
};
struct wsgi_environ { const struct environ_item *items; linkpy_dict_len len; };
extern int f(int target, struct wsgi_environ environ);' \
    --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'struct wsgi_lines { struct wsgi_data *items; long unsigned int len; };'
has 'struct wsgi_line { enum : unsigned int { e0 = 0, e1 = 1, e2 = 2 } kind; union { struct wsgi_data data; } u; };'
has 'struct wsgi_input { struct wsgi_data (*read)(void *, const long int *); struct wsgi_lines (*readlines)(void *, struct linkpy_object *); struct wsgi_line (*next)(void *); void *self; };'
has 'struct environ_item { struct wsgi_str key; struct { enum : unsigned int { e0 = 0, e1 = 1, e2 = 2 } kind; union { struct wsgi_str str; struct wsgi_input input; } u; } value; };'
has 'struct wsgi_environ { const struct environ_item *items; linkpy::py::dict_len len; };'

lengths='#include "linkpy.h"
'
alone="a linkpy_len has to follow a pointer to its data"
refused len_alone "${lengths}extern int f(linkpy_len n);" "parameter 'n': $alone"
refused len_after_number "${lengths}struct o { int n; linkpy_len len; }; extern int f(struct o p);" "parameter 'p': $alone (member 'len')"
refused len_twice "${lengths}struct o { const unsigned char *p; linkpy_len len; linkpy_len more; }; extern int f(struct o p);" "parameter 'p': $alone (member 'more')"
refused len_of_pointer "${lengths}struct o { int n; int *p; linkpy_len len; }; extern int f(struct o p);" "parameter 'p': $alone (member 'len')"
refused len_in_function "${lengths}struct cb { int (*fn)(void *s, linkpy_len n); void *self; }; extern int f(struct cb c);" \
    "parameter 'c': argument 1 of its function, 'linkpy_len': $alone"
refused len_not_const "${lengths}struct cb { int (*fn)(void *s, unsigned char *p, linkpy_len n); void *self; }; extern int f(struct cb c);" \
    "parameter 'c': argument 1 of its function, 'unsigned char \*': takes no Python value"
refused len_result "${lengths}extern linkpy_len f(int a);" "return type 'linkpy_len': the types of linkpy.h cannot be returned to C"
refused len_parameter "${lengths}extern int f(const unsigned char *p, linkpy_len n);" \
    "parameter 'p': a pointer with a linkpy_len cannot be passed to Python; pass a struct of them"

casts='#include "linkpy_dlfcn.h"
'
of=h
refused cast_parameter "${casts}typedef int h(int *p);" "parameter 1: 'int \*' cannot be passed to Python"
refused cast_variadic "${casts}typedef int h(int x, ...);" "is variadic or has no prototype"
refused cast_result "${casts}typedef int *h(void);" "returns a pointer, 'int \*'"
refused cast_object_member "${casts}struct o { int x; linkpy_object c; }; typedef struct o h(void);" \
    "returns 'struct o', which has a type of linkpy.h in it"
for member in 'char *name' 'void *p' 'long double d' 'int a[3]' 'struct { int x; void *p; } in'; do
    refused cast_result_member "${casts}struct o { int n; $member; }; typedef struct o h(void);" \
        "returns 'struct o': takes no Python value (member '"
done
refused cast_long_double "${casts}typedef long double h(void);" "returns 'long double': takes no Python value"
refused cast_bit_field "${casts}struct o { int n : 3; }; typedef struct o h(void);" "returns 'struct o': 'n' is a bit-field"
accepted cast_result_struct "${casts}struct in { double d; }; struct o { int n; char name[8]; struct in in; _Bool b; }; typedef struct o h(void);"
second="${casts}typedef int h(long);"
refused cast_twice "${casts}typedef int h(int);" "has two different types"
second="${casts}typedef int h(int x);"
accepted cast_same "${casts}typedef int h(int);"
second=
refused cast_host "${casts}typedef int h(int);" "linkpy_cast is only supported from C to Python" \
    --host lua --host-template "$host_template"
accepted cast_object "${casts}typedef linkpy_object f(void);"
accepted cast_object_parameter "${casts}typedef void f(linkpy_object o);"
accepted cast_no_types "$casts"
accepted cast_unmarked "typedef int h(int *p); extern int f(int a);"
accepted cast_spelling "${casts}#include <stddef.h>
struct text { const linkpy_latin1 *data; size_t len; };
struct request { struct text method; };
struct reply { enum { E, A } kind; union { int status; } u; };
typedef struct reply handler(struct request r);
typedef void put(int i, const char *s);
typedef void (*not_a_cast)(int *p);
typedef unsigned int (*nor_this)(int *p);" --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has '#include <pydlfcn.hpp>'
has 'struct text { const linkpy::py::latin1 *data; long unsigned int len; };'
has 'struct reply { enum : unsigned int { e0 = 0, e1 = 1 } kind; union { int status; } u; };'
has 'linkpy::py::cast_to<struct reply (*)(struct request)>,'
has 'linkpy::py::cast_to<void (*)(int, const char *)>,'
case $source in *linkpy_module_open*|*not_a_cast*|*nor_this*) echo "more than the types in the source"; exit 1 ;; esac

# By reference: pointers to structs in casts and in functions that are returned.
environ='struct cb { int (*fn)(void *self, int n); void *self; };
struct item { linkpy_str key; struct { enum { E, S, C } kind; union { linkpy_str s; struct cb *c; } u; } value; };
struct environ { const struct item *items; linkpy_dict_len len; };
'
accepted ref_dict "${casts}${environ}typedef int h(const struct environ *e, struct cb *c);" --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'linkpy::py::cast_to<int (*)(const struct environ *, struct cb *)>,'
has 'struct item { struct linkpy_str key; struct { enum : unsigned int { e0 = 0, e1 = 1, e2 = 2 } kind; union { struct linkpy_str s; struct cb *c; } u; } value; };'
has 'struct cb { int (*fn)(void *, int); void *self; };'
accepted ref_members "${casts}struct in { double d; }; struct node { int n; char name[8]; const char *s; struct in in; const struct in *far; struct node *next;
    const unsigned char *body; linkpy_len len; struct in *ins; linkpy_len count; };
typedef int h(struct node *n);" --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'struct node { int n; char name[8]; const char *s; struct in in; const struct in *far; struct node *next; const unsigned char *body; linkpy::py::data_len len; struct in *ins; linkpy::py::data_len count; };'
accepted ref_pairs "${casts}struct in { double d; }; typedef int h(const unsigned char *body, linkpy_len len, struct in *ins, linkpy_len count);" --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'linkpy::py::cast_to<int (*)(const unsigned char *, linkpy::py::data_len, struct in *, linkpy::py::data_len)>,'
has 'struct in { double d; };'
refused ref_undefined "${casts}struct in; typedef int h(int n, const struct in *i);" "parameter 2: 'struct in' cannot be passed to Python"
refused ref_void_member "${casts}struct in { int n; void *p; }; typedef int h(const struct in *i);" "parameter 1: 'void \*' cannot be passed to Python (member 'p')"
refused ref_undefined_member "${casts}struct un; struct in { int n; struct un *p; }; typedef int h(const struct in *i);" "parameter 1: 'struct un' cannot be passed to Python (member 'p')"
refused ref_unnamed_member "${casts}struct in { int n; struct { int m; } p; }; typedef int h(const struct in *i);" "parameter 1: is an unnamed struct; give it a name (member 'p')"
refused ref_unnamed "${casts}typedef struct { int n; } in; typedef int h(const in *i);" "parameter 1: is an unnamed struct; give it a name"
refused ref_len_alone "${casts}typedef int h(int n, linkpy_len len);" "parameter 1: $alone"
refused ref_len_first "${casts}typedef int h(linkpy_len len);" "parameter 1: $alone"
refused ref_in_value "${casts}struct in { int n; }; struct o { int n; struct in *p; }; typedef int h(struct o p);" "parameter 1: 'struct in \*' cannot be passed to Python (member 'p')"
refused ref_in_both "${casts}struct in { int n; }; struct o { int n; struct in *p; }; struct both { int n; struct o o; struct in *i; };
typedef int h(const struct both *b, struct o p);" "parameter 2: 'struct in \*' cannot be passed to Python (member 'p')"
refused ref_result "${casts}struct in { int n; }; struct o { struct in *(*fn)(void *s); void *self; }; typedef int h(const struct o *p);" \
    "parameter 1: its function returns 'struct in \*': 'struct in \*' cannot be passed to Python"
refused ref_host "${casts}${environ}typedef int h(const struct environ *e);" "linkpy_cast is only supported from C to Python" \
    --host lua --host-template "$host_template"
arms="struct in { int n; }; struct s { enum { E, A } kind; union { int (*g)(struct in *i, const unsigned char *body, linkpy_len len); } u; }; $f"
accepted ref_arm "${lengths}$arms" --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'union { int (*g)(struct in *, const unsigned char *, linkpy::py::data_len); } u;'
has 'struct in { int n; };'
accepted ref_arm_address "struct in { void *p; }; struct s { enum { E, A } kind; union { int (*g)(struct in *i); } u; }; $f" --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'union { int (*g)(void *); } u;'

# What C gives away: a block of bytes without a length has the block's.
of='m\.f'
accepted body_result "struct lines { unsigned char **items; long len; }; struct line { enum { E, L, N } kind; union { unsigned char *line; } u; };
struct in { unsigned char *(*read)(void *s, const long *n); struct lines (*lines)(void *s); struct line (*next)(void *s); void *self; };
extern int f(int a, struct in i);" --keep-source "$tmp/stub.cpp"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'struct lines { unsigned char **items; long int len; };'
has 'struct in { unsigned char *(*read)(void *, const long int *); struct lines (*lines)(void *); struct line (*next)(void *); void *self; };'
refused body_const "$(bound 'const unsigned char *(*fn)(void *s)')" \
    "parameter 'c': its function returns 'const unsigned char \*': 'const unsigned char \*' cannot be passed to Python"
refused body_const_items "struct lines { unsigned char *const *items; long len; }; $(bound 'struct lines (*fn)(void *s)')" \
    "parameter 'c': its function returns 'struct lines': .* cannot be passed to Python (member 'items')"
refused body_argument "${lengths}struct o { unsigned char *p; int n; int m; linkpy_object x; }; extern int f(int a, struct o c);" \
    "parameter 'c': 'unsigned char \*' cannot be passed to Python (member 'p')"
of=h
refused body_lent "${casts}struct o { unsigned char *p; int n; int m; }; typedef int h(const struct o *c);" \
    "parameter 1: 'unsigned char \*' cannot be passed to Python (member 'p')"

of=h
unnamed="parameter 1: is an unnamed struct; give it a name"
for body in "const unsigned char *data; size_t len;" "const struct in *items; size_t len;" "const struct item *items; linkpy_dict_len len;" \
    "int (*fn)(void *s); void *self;" "int _0; int _1;" "int x;"; do
    refused ref_unnamed_kind "${casts}struct in { int n; }; struct item { int key; int value; }; typedef struct { $body } body_t; typedef int h(const body_t *b);" "$unnamed"
done
refused ref_unnamed_dict "${casts}struct item { int key; int value; }; struct o { int n; struct { const struct item *items; linkpy_dict_len len; } d; }; typedef int h(const struct o *b);" \
    "$unnamed (member 'd')"
refused ref_nameless "${casts}struct o { int n; struct { int m; int k; }; }; typedef int h(const struct o *b);" "parameter 1: has a member without a name"
refused ref_volatile "${casts}struct in { int n; }; typedef int h(volatile struct in *b);" "parameter 1: 'volatile struct in \*' cannot be passed to Python"
refused ref_keyword "${casts}struct in { int class; }; typedef int h(struct in *b);" "parameter 1: 'class' is a keyword of C++"
refused ref_empty "${casts}struct in { int n; char z[0]; }; typedef int h(struct in *b);" "parameter 1: 'z' has no size"
refused ref_empty_struct "${casts}struct e { }; struct in { int n; struct e z; }; typedef int h(struct in *b);" "parameter 1: 'z' has no size"
refused ref_system "${casts}#include <time.h>
typedef int h(const struct timespec *t);" "parameter 1: 'struct timespec' is defined by a system header"
refused ref_char_len "${casts}typedef int h(const char *p, linkpy_len n);" "parameter 1: a char \* with a linkpy_len has to be a linkpy_latin1 \*, linkpy_utf8 \* or unsigned char \*"
arm='struct s { enum { E, A } kind; union { int (*g)'
of='m\.f'
compiled arm_addresses "#include <time.h>
typedef struct { const unsigned char *data; size_t len; } body_t; struct k { int class; }; struct in { int n; };
$arm(const body_t *b, struct timespec *t, struct k *k, volatile struct in *v); } u; }; $f"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'union { int (*g)(void *, void *, void *, void *); } u;'
compiled every_kind "${casts}struct in { int n; const struct in *next; }; struct plain { int n; }; struct plains { struct plain *items; short len; };
struct text { linkpy_latin1 *data; int len; }; struct bytes { unsigned char *data; unsigned char len; }; struct ins { struct in *items; short len; };
struct item { struct text key; int value; }; struct items { struct item *items; linkpy_dict_len len; };
struct cb { struct plain (*fn)(void *s, struct plains i, const char *t, linkpy_object o); void *self; };
struct obj { unsigned char *(*a)(void *s); struct plains (*b)(void *s, const long *n); void *self; };
struct tup { struct in *_0; int _1; }; struct tag { enum { E, T, U, V, N } kind; union { struct tup t; struct in in; struct ins *i; } u; };
typedef struct { enum { E2, T2 } kind; union { struct in in; } u; } any;
struct all { struct text t; struct bytes b; struct ins i; struct items d; struct cb c; struct obj o; struct tup p; struct tag g; any a;
    const struct text *tp; struct bytes *bp; struct ins *ip; const struct items *dp; struct cb *cp; struct obj *op; struct tup *pp; struct tag *gp; const any *ap;
    struct { const linkpy_latin1 *data; size_t len; } inside; struct { int _0; int _1; } pair; char name[4]; const char *s; };
typedef void h(const struct all *a, struct text *t, const struct bytes *b, struct ins *i, struct items *d, struct cb *c, struct obj *o, struct tup *p, struct tag *g, const any *y,
    struct plains v, struct tup *n, linkpy_len m);"

# Members of a struct from Python that point to const: optional.
of='m\.f'
compiled optional_members "#include \"linkpy.h\"
struct part { const unsigned char *data; linkpy_len len; }; struct parts { const struct part *items; size_t len; };
struct message { linkpy_str type; const int *status; const struct parts *parts; const struct part *body; const _Bool *more; const char *text; };
struct cb { void (*fn)(void *s, struct message m); void *self; }; extern int f(struct cb c);"
source=$(tr -s ' \n' '  ' < "$tmp/stub.cpp" | sed 's/\* /*/g')
has 'struct message { struct linkpy_str type; const int *status; const struct parts *parts; const struct part *body; const bool *more; const char *text; };'
refused optional_not_const "struct part { int x; }; struct message { int n; struct part *p; }; struct cb { void (*fn)(void *s, struct message m); void *self; }; extern int f(int a, struct cb c);" \
    "parameter 'c': argument 1 of its function, 'struct message': takes no Python value (member 'p')"
refused optional_unknown "struct part; struct message { int n; const struct part *p; }; struct cb { void (*fn)(void *s, struct message m); void *self; }; extern int f(int a, struct cb c);" \
    "parameter 'c': argument 1 of its function, 'struct message': takes no Python value (member 'p')"
refused optional_system "#include <time.h>
struct message { int n; const struct timespec *p; }; struct cb { void (*fn)(void *s, struct message m); void *self; }; extern int f(int a, struct cb c);" \
    "parameter 'c': argument 1 of its function, 'struct message': 'struct timespec' is defined by a system header (member 'p')"

module=shop.web of='shop\.web\.f'
refused 'a function of a module in a package' 'union u { int i; }; extern union u f(void);' '.*union'
module=m of='m\.f'

# Names that are declared for dlsym, not to be linked.
dl='#include "linkpy_dlfcn.h"
typedef linkpy_object made(void); struct methods { int (*size)(void); };'
accepted 'a name by its typedef' "$dl extern made f;"
compiled 'a struct of methods' "$dl extern struct methods f; typedef struct methods *h(void);"
compiled 'forms of the declaration' "$dl typedef const struct methods m; typedef struct methods *plain(void); typedef const struct methods *constant(void);
extern const struct methods f; extern m g, h; extern struct inside { int (*delete)(int n); int (*throw)(void); } i;"
source=$(cat "$tmp/stub.cpp")
for name in f g h i; do has "{\"m\", {\"$name\", "; done
refused 'a pointer to methods' "$dl extern struct methods *f;" 'is a pointer to a struct of methods; declare the struct'
refused 'a struct that is none of methods' "$dl struct mixed { int (*size)(void); int n; }; extern struct mixed f;" "is no struct of methods: 'n' is no function pointer"
refused 'one with a self' "$dl struct self { int (*size)(void *self); void *self; }; extern struct self f;" "is no struct of methods: 'self' is no function pointer"
refused 'an empty struct' "$dl struct none { }; extern struct none f;" 'is no struct of methods: it is empty'
refused 'a method of a refused type' "$dl struct bad { int (*print)(const char *s, ...); }; extern struct bad f;" "method 'print' is variadic"
of=h
refused 'a result with a method of a refused type' "$dl struct bad { int (*print)(const char *s, ...); }; typedef struct bad *h(void);" "returns a struct whose method 'print' is variadic"
refused 'a pointer to another struct' "$dl struct other { int n; }; typedef struct other *h(void);" 'returns a pointer'
of='m\.f'
compiled 'a function that returns a function' '#include "linkpy_dlfcn.h"
typedef int g(int a, int b); typedef g *h(void); typedef h *f(const char *s);'
of=f
refused 'a returned function of a refused type' '#include "linkpy_dlfcn.h"
typedef int g(int a, ...); typedef g *f(void);' 'returns a function that is variadic'
of='m\.f'
refused 'a function to link that returns a function' 'typedef int g(int a); extern g * f(void);' "return type 'g \*': a function can only be returned in a tagged struct"
echo "refused_types: ok"
