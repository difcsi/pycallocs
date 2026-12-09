// The uniqtype mode's core on its own: libfns.so's functions typed by
// liballocs (resolve, type_info), a libffi closure in a slot, and the error
// hand-off a host module reads.
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <uniqtype.h>
#include "uqcore.hpp"

using namespace linkpy::uq;

extern "C" {
struct pt;
union u;
int add(int, int);
double scale(double, int);
double norm1(struct pt);
int takes_union(union u);
char *name(void);
int deref(int *);
int slen(const char *);
int ufirst(unsigned char *);
int vsum(int, ...);
struct bf;
struct f2;
struct tag;
int takes_bf(struct bf);
float sum_f2(struct f2);
int tag0(struct tag);
int stub_add(int, int);
void **stub_slot_addr(void);
}

static int failures;
#define CHECK(c) \
    do { if (!(c)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void *slots[13];

static Function fn(const char *n, void *f, int i)
{
    Function r{};
    r.name = n;
    r.module = "fns";
    r.fn = f;
    r.slot = &slots[i];
    return r;
}

static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

// The test handler: the sum of the int arguments, widened as libffi wants it.
static Function *seen;
static int seen_host = -1;
static void sum_ints(ffi_cif *cif, void *ret, void **args, void *user)
{
    // As a callee runtime does: is this entry the host's own call?
    seen_host = linkpy_uq_in_host_call();
    seen = static_cast<Function *>(user);
    int sum = 0;
    for (unsigned i = 0; i < cif->nargs; ++i)
        sum += *static_cast<int *>(args[i]);
    *static_cast<ffi_sarg *>(ret) = sum;
}

int main()
{
    Function f_add = fn("add", (void *) add, 0), f_scale = fn("scale", (void *) scale, 1),
             f_norm1 = fn("norm1", (void *) norm1, 2), f_union = fn("takes_union", (void *) takes_union, 3),
             f_name = fn("name", (void *) name, 4), f_deref = fn("deref", (void *) deref, 5),
             f_vsum = fn("vsum", (void *) vsum, 6);

    std::string e;
    CHECK((e = resolve(f_add)) == "");
    CHECK(f_add.ret && f_add.ret->kind == Kind::SInt && f_add.params.size() == 2);
    CHECK((e = resolve(f_scale)) == "");
    CHECK(f_scale.ret && f_scale.ret->kind == Kind::Float && f_scale.params.size() == 2
          && f_scale.params[0]->kind == Kind::Float && f_scale.params[1]->kind == Kind::SInt);
    CHECK((e = resolve(f_norm1)) == "");
    CHECK((e = resolve(f_union)).find("union") != std::string::npos);
    std::fprintf(stderr, "takes_union: %s\n", e.c_str());
    CHECK(has(e = resolve(f_name), "pointer"));
    std::fprintf(stderr, "name: %s\n", e.c_str());
    CHECK(has(e = resolve(f_vsum), "variadic"));
    // By the flag, not the name: liballocstool sets it.
    CHECK(f_vsum.type && f_vsum.type->un.subprogram.is_va);
    std::fprintf(stderr, "vsum: %s\n", e.c_str());

    Function f_bf = fn("takes_bf", (void *) takes_bf, 7), f_f2 = fn("sum_f2", (void *) sum_f2, 8),
             f_tag = fn("tag0", (void *) tag0, 9);
    CHECK(has(e = resolve(f_bf), "bit-field a"));
    std::fprintf(stderr, "takes_bf: %s\n", e.c_str());
    CHECK(has(e = resolve(f_f2), "array of float"));
    std::fprintf(stderr, "sum_f2: %s\n", e.c_str());
    CHECK((e = resolve(f_tag)) == "");
    CHECK(f_tag.params.size() == 1 && f_tag.params[0]->kind == Kind::Struct
          && f_tag.params[0]->members.size() == 1 && !f_tag.params[0]->has_padding
          && f_tag.params[0]->members[0].type->kind == Kind::CharArray
          && f_tag.params[0]->members[0].type->length == 8);

    // A pointer parameter resolves, but crosses to another VM only by reference.
    CHECK((e = resolve(f_deref)) == "");
    CHECK(f_deref.params.size() == 1 && f_deref.params[0]->kind == Kind::Pointer);
    CHECK(has(e = cross_reject(f_deref, false), "by-reference does not cross language boundaries"));
    std::fprintf(stderr, "deref: %s\n", e.c_str());
    CHECK(cross_reject(f_deref, true) == "");

    // A string is a pointer to plain char; unsigned char * is a buffer.
    Function f_slen = fn("slen", (void *) slen, 10), f_ufirst = fn("ufirst", (void *) ufirst, 11);
    CHECK((e = resolve(f_slen)) == "" && f_slen.params.size() == 1 && f_slen.params[0]->kind == Kind::CharPtr);
    CHECK((e = resolve(f_ufirst)) == "" && f_ufirst.params.size() == 1
          && f_ufirst.params[0]->kind == Kind::Pointer);
    CHECK(cross_reject(f_add, false) == "");

    // A stub is a jump through its own slot; anything else is refused.
    Function f_stub = fn("stub_add", (void *) stub_add, 12);
    CHECK(has(e = check_stub(f_stub), "stub is not a plain jump through its slot"));
    std::fprintf(stderr, "stub_add, another slot: %s\n", e.c_str());
    f_stub.slot = stub_slot_addr();
    CHECK((e = check_stub(f_stub)) == "");
    CHECK(has(e = check_stub(f_add), "stub is not a plain jump through its slot"));
    std::fprintf(stderr, "add: %s\n", e.c_str());

    // Again: the first call's ffi_types are freed, the result is the same.
    CHECK((e = resolve(f_norm1)) == "" && f_norm1.params.size() == 1 && f_norm1.ret_ffi
          && f_norm1.arg_ffi.size() == 1 && f_norm1.arg_ffi[0]->size == 16);

    // struct pt { int x; double y; }: 4 bytes after x that no member covers.
    CHECK(f_norm1.params.size() == 1);
    if (f_norm1.params.size() == 1)
    {
        const TypeInfo *t = f_norm1.params[0];
        CHECK(t == type_info(t->t));
        CHECK(t->kind == Kind::Struct && t->size == 16 && t->has_padding);
        CHECK(t->members.size() == 2);
        if (t->members.size() == 2)
        {
            CHECK(!std::strcmp(t->members[0].name, "x") && t->members[0].offset == 0
                  && t->members[0].type->kind == Kind::SInt);
            CHECK(!std::strcmp(t->members[1].name, "y") && t->members[1].offset == 8
                  && t->members[1].type->kind == Kind::Float);
        }
    }

    // add's slot holds a closure into the handler, with add's Function as its data.
    CHECK(install_closure(f_add, sum_ints));
    CHECK(slots[0] != nullptr);
    if (slots[0])
    {
        int r = reinterpret_cast<int (*)(int, int)>(slots[0])(2, 3);
        CHECK(r == 5);
        CHECK(seen == &f_add);
    }
    std::size_t n = 0;
    Function *const *all = linkpy_uq_functions(&n);
    CHECK(n == 1 && all[0] == &f_add);
    Function *copy[2] = {};
    CHECK(linkpy_uq_functions_copy(nullptr, 0) == 1);
    CHECK(linkpy_uq_functions_copy(copy, 2) == 1 && copy[0] == &f_add && !copy[1]);

    // The test runs in libfns.so's directory.
    std::string dir = init_lib_dir(f_add);
    char here[PATH_MAX];
    CHECK(realpath(".", here) && dir == here);
    std::fprintf(stderr, "init_lib_dir: %s\n", dir.c_str());

    char buf[8] = "x";
    CHECK(!linkpy_uq_take_error(buf, sizeof buf));
    linkpy_uq_set_error("e");
    CHECK(linkpy_uq_take_error(buf, sizeof buf) == 1 && !std::strcmp(buf, "e"));
    CHECK(linkpy_uq_take_error(buf, sizeof buf) == 0);
    // An error already pending is kept: the first is the cause.
    linkpy_uq_set_error("first");
    linkpy_uq_set_error("second");
    CHECK(linkpy_uq_take_error(buf, sizeof buf) == 1 && !std::strcmp(buf, "first"));
    CHECK(linkpy_uq_take_error(buf, sizeof buf) == 0);

    // host_enter arms one closure entry: the host's own. An entry nested in
    // it (the callee calling C calling another stub) is not the host's.
    CHECK(!linkpy_uq_in_host_call());
    linkpy_uq_host_enter();
    CHECK(linkpy_uq_in_host_call() == 1);
    CHECK(linkpy_uq_in_host_call() == 0);
    linkpy_uq_host_leave();
    CHECK(!linkpy_uq_in_host_call());
    if (slots[0])
    {
        auto add_slot = reinterpret_cast<int (*)(int, int)>(slots[0]);
        linkpy_uq_host_enter();
        add_slot(1, 1);
        CHECK(seen_host == 1);
        add_slot(1, 1);
        CHECK(seen_host == 0);
        linkpy_uq_host_leave();
        // A host_leave with no entry in between disarms it.
        linkpy_uq_host_enter();
        linkpy_uq_host_leave();
        add_slot(1, 1);
        CHECK(seen_host == 0);
    }

    if (failures)
        return 1;
    std::printf("ok\n");
    return 0;
}
