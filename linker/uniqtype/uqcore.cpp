#include "uqcore.hpp"
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <dlfcn.h>
#include <dwarf.h>
#include <link.h>
#include <uniqtype.h>
#include "ffitypes.h"

// Weak, so a runtime loaded without liballocs links and gets no type, as it
// does from liballocs_dummyweaks.so when the preload is absent.
extern "C" struct uniqtype *__liballocs_get_alloc_type(void *obj) __attribute__((weak));
// false in dummyweaks; the preload's comes first when it is loaded.
extern "C" bool __liballocs_is_initialized __attribute__((weak));

namespace linkpy::uq {

namespace {

// __liballocs_uniqtype_name is weak (uniqtype-defs.h), and NULL in dummyweaks.
std::string name_of(const struct uniqtype *u)
{
    const char *n = __liballocs_uniqtype_name ? __liballocs_uniqtype_name(u) : nullptr;
    return n ? n : "?";
}

const struct uniqtype *memb_type(const struct uniqtype *u, unsigned i) { return u->related[i].un.memb.ptr; }
unsigned memb_off(const struct uniqtype *u, unsigned i) { return u->related[i].un.memb.off; }

bool is_bit_field(const struct uniqtype *u) { return UNIQTYPE_KIND(u) == BASE && UNIQTYPE_IS_BIT_GRANULARITY_BASE_TYPE(u); }

// uniqtypes do not tell a union from a struct: a union's members all start at 0.
bool is_union(const struct uniqtype *u)
{
    unsigned n = u->un.composite.nmemb;
    if (n < 2)
        return false;
    for (unsigned i = 0; i < n; ++i)
        if (memb_off(u, i) != 0 || is_bit_field(memb_type(u, i)))
            return false;
    return true;
}

bool is_char(const struct uniqtype *u)
{
    return u && UNIQTYPE_KIND(u) == BASE && UNIQTYPE_SIZE_IN_BYTES(u) == 1 && !is_bit_field(u)
        && (u->un.base.enc == DW_ATE_signed_char || u->un.base.enc == DW_ATE_unsigned_char);
}

// liballocstool sets is_va from the DWARF's unspecified parameters. An
// older one wrote 0, but the symbol name still says so:
// "..._FUN_FROM_<args>__VA___FUN_TO_<ret>". The last __FUN_TO_ is f's own
// unless its return type is a function pointer, which resolve has refused
// before asking.
bool is_variadic(const Function &fn, const struct uniqtype *f)
{
    if (f->un.subprogram.is_va)
        return true;
    const char *sym = __liballocs_uniqtype_symbol_name ? __liballocs_uniqtype_symbol_name(f) : nullptr;
    // No name to read: is_va decides, as it does for any current -meta.so.
    if (!sym)
        return false;
    std::string_view s(sym);
    std::size_t to = s.rfind("__FUN_TO_");
    if (to == s.npos || !s.substr(0, to).ends_with("__VA_"))
        return false;
    std::fprintf(stderr, "linkpy: WARNING: %s.%s: its liballocs type says variadic only by name, "
                 "not by is_va: its -meta.so is from a liballocs older than the is_va fix; rebuild "
                 "the stub library with the current liballocs\n", fn.module, fn.name);
    return true;
}

bool int_size(unsigned size) { return size == 1 || size == 2 || size == 4 || size == 8; }

// liballocs names base types by encoding and bits ("int$$32").
std::string spell_base(const struct uniqtype *u)
{
    static const char *const ints[] = {"", "char", "short", "", "int", "", "", "", "long"};
    static const char *const floats[] = {"", "", "", "", "float", "", "", "", "double"};
    const unsigned size = UNIQTYPE_SIZE_IN_BYTES(u);
    switch (u->un.base.enc)
    {
    case DW_ATE_boolean: return "_Bool";
    case DW_ATE_signed_char: if (size == 1) return "char"; break;
    case DW_ATE_unsigned_char: if (size == 1) return "unsigned char"; break;
    case DW_ATE_signed: if (size < 9 && *ints[size]) return size == 1 ? "signed char" : ints[size]; break;
    case DW_ATE_unsigned: if (size < 9 && *ints[size]) return std::string("unsigned ") + ints[size]; break;
    case DW_ATE_float:
        if (size == 16) return "long double";
        if (size < 9 && *floats[size]) return floats[size];
        break;
    }
    return name_of(u);
}

// The type as C spells it, for messages.
std::string spell(const struct uniqtype *u)
{
    if (!u)
        return "void";
    switch (UNIQTYPE_KIND(u))
    {
    case VOID: return "void";
    case BASE: return spell_base(u);
    case ENUMERATION: return "enum " + name_of(u);
    case ADDRESS: return spell(u->related[0].un.t.ptr) + " *";
    case ARRAY:
        return spell(UNIQTYPE_ARRAY_ELEMENT_TYPE(u)) + "["
            + ((unsigned) UNIQTYPE_ARRAY_LENGTH(u) == UNIQTYPE_ARRAY_LENGTH_UNBOUNDED
                   ? "" : std::to_string(UNIQTYPE_ARRAY_LENGTH(u))) + "]";
    case COMPOSITE: return (is_union(u) ? "union " : "struct ") + name_of(u);
    default: return name_of(u);
    }
}

const TypeInfo void_info{Kind::Void, 0, nullptr};

std::mutex types_mutex;
std::unordered_map<const struct uniqtype *, std::unique_ptr<TypeInfo>> types;

const TypeInfo *info(const struct uniqtype *t);

void fill_struct(TypeInfo &ti)
{
    const struct uniqtype *t = ti.t;
    unsigned n = t->un.composite.nmemb;
    const char **names = UNIQTYPE_COMPOSITE_SUBOBJ_NAMES(t);
    for (unsigned i = 0; i < n; ++i)
        if (is_bit_field(memb_type(t, i)))
        {
            ti.why = std::string("bit-field ") + (names ? names[i] : "?") + " of " + spell(t);
            return;
        }
    if (is_union(t))
    {
        ti.why = spell(t);
        return;
    }
    if (n && !names)
    {
        ti.why = spell(t) + " without member names";
        return;
    }
    unsigned long covered = 0;
    for (unsigned i = 0; i < n; ++i)
    {
        const TypeInfo *m = info(memb_type(t, i));
        if (m->kind == Kind::Unsupported)
        {
            ti.why = m->why + " (member " + names[i] + " of " + spell(t) + ")";
            ti.members.clear();
            return;
        }
        // The JIT marshallers convert no pointer member but char *, and a
        // proxy member would cross languages by reference unchecked.
        if (m->kind == Kind::Pointer)
        {
            ti.why = std::string("pointer member ") + names[i] + " of " + spell(t);
            ti.members.clear();
            return;
        }
        ti.members.push_back({names[i], memb_off(t, i), m});
        covered += m->size;
    }
    ti.has_padding = covered != ti.size;
    ti.kind = Kind::Struct;
}

// Kind::Unsupported, with why, unless a case says otherwise.
void fill(TypeInfo &ti)
{
    const struct uniqtype *t = ti.t;
    switch (UNIQTYPE_KIND(t))
    {
    case VOID: ti.kind = Kind::Void; return;
    case BASE:
        if (is_bit_field(t))
        {
            ti.why = "bit-field of " + spell(t);
            return;
        }
        switch (t->un.base.enc)
        {
        case DW_ATE_boolean: ti.kind = Kind::Bool; return;
        case DW_ATE_signed:
        case DW_ATE_signed_char:
            if (int_size(ti.size))
                ti.kind = Kind::SInt;
            break;
        case DW_ATE_unsigned:
        case DW_ATE_unsigned_char:
            if (int_size(ti.size))
                ti.kind = Kind::UInt;
            break;
        case DW_ATE_float:
            if (ti.size == 4 || ti.size == 8)
                ti.kind = Kind::Float;
            break;
        }
        if (ti.kind == Kind::Unsupported)
            ti.why = spell(t);
        return;
    // C enum constants are int: liballocs records no underlying type.
    case ENUMERATION:
        if (int_size(ti.size))
            ti.kind = Kind::SInt;
        else
            ti.why = spell(t);
        return;
    // Only char * is a string, as in the JIT marshallers and the auditor's
    // cross rule; unsigned char * is a buffer. signed char * shares char's
    // encoding and so is a string too: uniqtypes cannot tell them apart.
    case ADDRESS:
    {
        const struct uniqtype *p = t->related[0].un.t.ptr;
        ti.kind = is_char(p) && p->un.base.enc == DW_ATE_signed_char ? Kind::CharPtr : Kind::Pointer;
        return;
    }
    case ARRAY:
    {
        const struct uniqtype *elem = UNIQTYPE_ARRAY_ELEMENT_TYPE(t);
        int len = UNIQTYPE_ARRAY_LENGTH(t);
        if (is_char(elem) && len > 0 && (unsigned) len != UNIQTYPE_ARRAY_LENGTH_UNBOUNDED)
        {
            ti.kind = Kind::CharArray;
            ti.length = len;
        }
        else
            ti.why = "array of " + spell(elem);
        return;
    }
    case COMPOSITE: fill_struct(ti); return;
    default: ti.why = spell(t); return;
    }
}

// Filled with no lock held: spell reaches liballocs' names, which take the
// loader's lock (dladdr), and a constructor binding under that lock waits
// for types_mutex. Two threads may fill one type: the first stored is kept
// and the other dropped, so each type has one TypeInfo, at one address. By-
// value types do not recurse through themselves, so no fill waits on its
// own.
const TypeInfo *info(const struct uniqtype *t)
{
    if (!t)
        return &void_info;
    {
        std::lock_guard lock(types_mutex);
        auto it = types.find(t);
        if (it != types.end())
            return it->second.get();
    }
    auto ti = std::make_unique<TypeInfo>(TypeInfo{Kind::Unsupported, UNIQTYPE_SIZE_IN_BYTES(t), t});
    fill(*ti);
    std::lock_guard lock(types_mutex);
    return types.try_emplace(t, std::move(ti)).first->second.get();
}

std::mutex functions_mutex;
std::vector<Function *> functions;

// Armed by host_enter for the one closure entry the host is about to make.
thread_local bool host_armed;
thread_local bool error_pending;
thread_local std::string error_text;

// ffitypes.c allocates struct ffi_types; they live as long as the cif.
void drop_ffi(Function &f)
{
    for (ffi_type *a : f.arg_ffi)
        if (a)
            free_ffi_type(a);
    if (f.ret_ffi)
        free_ffi_type(f.ret_ffi);
    f.arg_ffi.clear();
    f.ret_ffi = nullptr;
}

} // namespace

const TypeInfo *type_info(const struct uniqtype *t) { return info(t); }

std::string resolve(Function &f)
{
    // A second resolve starts afresh.
    drop_ffi(f);
    f.params.clear();
    f.type = __liballocs_get_alloc_type ? __liballocs_get_alloc_type(f.fn) : nullptr;
    if (!f.type)
        return "no liballocs type for this function; run with LD_PRELOAD=" LINKPY_LIBALLOCS_PRELOAD;
    if (UNIQTYPE_KIND(f.type) != SUBPROGRAM)
        return "liballocs types this function as " + spell(f.type) + ", not as a function";
    const unsigned nret = f.type->un.subprogram.nret, narg = f.type->un.subprogram.narg;
    f.ret = type_info(nret ? f.type->related[0].un.t.ptr : nullptr);
    if (f.ret->kind == Kind::Pointer || f.ret->kind == Kind::CharPtr)
        return "return type '" + spell(f.ret->t) + "' is a pointer";
    if (is_variadic(f, f.type))
        return "variadic functions are not supported";
    if (f.ret->kind == Kind::Unsupported)
        return "return type: " + f.ret->why + " is not supported";
    for (unsigned i = 0; i < narg; ++i)
    {
        const TypeInfo *p = type_info(f.type->related[nret + i].un.t.ptr);
        if (p->kind == Kind::Unsupported)
            return "parameter " + std::to_string(i + 1) + ": " + p->why + " is not supported";
        if (p->kind == Kind::Void)
            return "parameter " + std::to_string(i + 1) + " has type void";
        f.params.push_back(p);
    }

    f.ret_ffi = f.ret->kind == Kind::Void ? &ffi_type_void : ffi_type_for_uniqtype(f.ret->t);
    if (!f.ret_ffi)
        return "no libffi type for the return type '" + spell(f.ret->t) + "'";
    for (unsigned i = 0; i < narg; ++i)
    {
        f.arg_ffi.push_back(ffi_type_for_uniqtype(f.params[i]->t));
        if (!f.arg_ffi.back())
        {
            std::string e = "no libffi type for parameter " + std::to_string(i + 1) + " '"
                + spell(f.params[i]->t) + "'";
            drop_ffi(f);
            return e;
        }
    }
    if (ffi_prep_cif(&f.cif, FFI_DEFAULT_ABI, narg, f.ret_ffi, f.arg_ffi.data()) != FFI_OK)
    {
        drop_ffi(f);
        return "libffi cannot describe this call (ffi_prep_cif failed)";
    }
    return "";
}

std::string check_stub(const Function &f)
{
    static const unsigned char endbr64[] = {0xf3, 0x0f, 0x1e, 0xfa};
    const auto *p = static_cast<const unsigned char *>(f.fn);
    if (!std::memcmp(p, endbr64, sizeof endbr64))
        p += sizeof endbr64;
    if (p[0] == 0xff && p[1] == 0x25)
    {
        std::int32_t rel;
        std::memcpy(&rel, p + 2, sizeof rel);
        if (reinterpret_cast<std::uintptr_t>(p + 6) + rel == reinterpret_cast<std::uintptr_t>(f.slot))
            return "";
    }
    return "stub is not a plain jump through its slot (compiler changed its code?)";
}

std::string cross_reject(const Function &f, bool cross_byref)
{
    if (cross_byref)
        return "";
    for (std::size_t i = 0; i < f.params.size(); ++i)
        if (f.params[i]->kind == Kind::Pointer)
            return std::string("cross-language call ") + f.module + "." + f.name + ": parameter "
                + std::to_string(i + 1) + " of type '" + spell(f.params[i]->t)
                + "' is passed by reference; by-reference does not cross language boundaries (v1) -- "
                  "only scalars, char* strings and by-value structs may cross";
    return "";
}

bool install_closure(Function &f, Handler h)
{
    void *code = nullptr;
    auto *cl = static_cast<ffi_closure *>(ffi_closure_alloc(sizeof(ffi_closure), &code));
    if (!cl)
        return false;
    if (ffi_prep_closure_loc(cl, &f.cif, h, &f, code) != FFI_OK)
    {
        ffi_closure_free(cl);
        return false;
    }
    {
        std::lock_guard lock(functions_mutex);
        try
        {
            functions.push_back(&f);
        }
        catch (const std::bad_alloc &)
        {
            ffi_closure_free(cl);
            return false;
        }
    }
    // Published: another thread may jump through the slot as it changes,
    // and must see the closure written before its address.
    __atomic_store_n(f.slot, code, __ATOMIC_RELEASE);
    return true;
}

std::string init_lib_dir(const Function &f)
{
    Dl_info info;
    if (!dladdr(f.fn, &info) || !info.dli_fname)
        return "";
    char real[PATH_MAX];
    if (!realpath(info.dli_fname, real))
        return "";
    char *slash = std::strrchr(real, '/');
    if (!slash)
        return "";
    return std::string(real, slash == real ? 1 : slash - real);
}

std::string lib_name(const Function &f)
{
    Dl_info info;
    if (!dladdr(f.fn, &info) || !info.dli_fname)
        return "";
    const char *slash = std::strrchr(info.dli_fname, '/');
    return slash ? slash + 1 : info.dli_fname;
}

bool liballocs_live() { return &__liballocs_is_initialized && __liballocs_is_initialized; }

const char *liballocs_preload() { return LINKPY_LIBALLOCS_PRELOAD; }

namespace {

// At stable addresses (a list), so a bind runs under its library's own lock
// only. deferred_mutex is held just to add or find one: defer takes it in a
// constructor, under the loader's lock, and a bind takes the loader's lock
// (dladdr, liballocs), so a bind under deferred_mutex could deadlock with a
// dlopen. Left open: a constructor's first call into a library another
// thread is binding waits for d.m under the loader's lock, and once
// librunt's orig_dladdr is resolved that bind waits for the loader's lock
// under d.m, so the two deadlock.
struct Deferred
{
    Function *fs;
    std::size_t n;
    LazyBind bind;
    std::mutex m;
    enum { Pending, Bound, Failed } state = Pending;
    std::size_t bad = 0;
    std::string what; // Failed: fs[bad]'s error, or a report
    bool report = false;
    bool refused = false; // Failed by linkpy_uq_refuse: what is its why
    bool unreported = false; // Failed, and linkpy_uq_bind_pending has not said so
};
std::mutex deferred_mutex;
std::list<Deferred> deferred;

} // namespace

bool in_dlopen()
{
    // librunt's dlopen wrapper (the liballocs preload's) sets its per-thread
    // __avoid_libdl_calls around the real dlopen, so a constructor finds it
    // set when a dlopen() is loading its library, and clear when ld.so runs
    // it at start-up, with no wrapper on the stack. dlsym, as it is TLS: a
    // weak reference to an absent TLS symbol is not safe. Without the
    // preload there is no flag, but no liballocs type either, and the
    // library is refused as at start-up. A load that bypasses the wrapper
    // (__libc_dlopen_mode, an audit module's) finds it clear too: a typed
    // library's refusal there exits 1, as at start-up, loudly.
    const auto *flag = static_cast<const bool *>(dlsym(RTLD_DEFAULT, "__avoid_libdl_calls"));
    return flag && *flag;
}

bool force_lazy()
{
    static const bool force = [] {
        const char *env = std::getenv("LINKPY_UQ_FORCE_LAZY");
        return env && std::strcmp(env, "1") == 0;
    }();
    return force;
}

namespace {

// Added as done is, Bound or Failed, or else Pending.
Deferred *add_deferred(Function *fs, std::size_t n, LazyBind bind, Deferred *done = nullptr)
{
    std::lock_guard lock(deferred_mutex);
    try
    {
        Deferred &d = deferred.emplace_back();
        d.fs = fs;
        d.n = n;
        d.bind = bind;
        if (done)
        {
            d.state = done->state;
            d.bad = done->bad;
            d.what = std::move(done->what);
            d.report = done->report;
            d.unreported = done->unreported;
        }
        return &d;
    }
    catch (const std::bad_alloc &)
    {
        return nullptr;
    }
}

} // namespace

bool run_bind(Deferred &d, const char *refusing);

bool bind_now(Function *fs, std::size_t n, LazyBind bind)
{
    // Bound before it is in the list, which only then lets another thread
    // take its lock (linkpy_uq_bind_pending, linkpy_uq_refuse) and wait there
    // for the loader's, which this dlopen holds, while this waits for its
    // lock. No other thread reaches its slots before dlopen returns, unless
    // a C program dlopen()s it RTLD_GLOBAL: another thread's lazy PLT
    // resolution can then reach a slot still at its thunk during the
    // constructor, and abort. The hosts open RTLD_LOCAL.
    Deferred done;
    done.fs = fs;
    done.n = n;
    done.bind = bind;
    run_bind(done, "load");
    return add_deferred(fs, n, bind, &done) != nullptr;
}

bool defer(Function *fs, std::size_t n, LazyBind bind)
{
    if (n > 0)
    {
        std::string lib = lib_name(fs[0]);
        std::fprintf(stderr, "linkpy: WARNING: %s: binding at the first call, not at load: %s\n",
                     lib.empty() ? "a stub library" : lib.c_str(),
                     force_lazy() ? "LINKPY_UQ_FORCE_LAZY=1 forces the lazy fallback; unset it to bind at load"
                                  : "liballocs had no type for it when its constructor ran; a liballocs that "
                                    "types a dlopen()ed library before its constructors run binds it at load");
    }
    return add_deferred(fs, n, bind) != nullptr;
}

// Under d.m. Whether this call is the one that failed.
bool run_bind(Deferred &d, const char *refusing)
{
    if (d.state != Deferred::Pending)
        return false;
    bool threw = true;
    try
    {
        d.what = d.bind(d.fs, d.n, d.bad, refusing);
        threw = false;
    }
    catch (const std::bad_alloc &)
    {
        d.what = "out of memory";
    }
    catch (...)
    {
        d.what = "unexpected C++ exception while binding";
    }
    // A throw is a function's error whatever bad was left at.
    d.report = !threw && d.bad == d.n && !d.what.empty();
    if (d.bad >= d.n)
        d.bad = 0;
    d.state = d.what.empty() ? Deferred::Bound : Deferred::Failed;
    d.unreported = d.state == Deferred::Failed;
    return d.unreported;
}

// linkpy_uq_lazy's: the code to go on to from slot. Every thread's first
// call through a deferred library's slots waits here for the one bind.
extern "C" __attribute__((visibility("hidden"))) void *linkpy_uq_lazy_bind(void **slot) noexcept
{
    Deferred *found = nullptr;
    const Function *called = nullptr;
    {
        std::lock_guard lock(deferred_mutex);
        for (Deferred &d : deferred)
            for (std::size_t i = 0; i < d.n && !found; ++i)
                if (d.fs[i].slot == slot)
                {
                    found = &d;
                    called = &d.fs[i];
                }
    }
    if (!found)
    {
        // A slot no library deferred: its thunk ran before linkpy_uq_bind did.
        std::fprintf(stderr, "linkpy: ERROR: a stub function was called before its library was bound "
                     "(from another library's constructor?)\n");
        std::abort();
    }
    std::lock_guard lock(found->m);
    run_bind(*found, "call into");
    if (found->state == Deferred::Failed && found->report)
    {
        std::fputs(found->what.c_str(), stderr);
        std::abort();
    }
    if (found->state == Deferred::Failed)
        fail(found->refused ? *called : found->fs[found->bad], found->what);
    return __atomic_load_n(slot, __ATOMIC_ACQUIRE);
}

// The lazy thunks' target. The caller's argument registers are saved around
// the bind and restored for the jump, so the closure sees the call as made;
// arguments on the stack are not touched. Entered as a function (the return
// address on top), so the stack is 16-byte aligned after the push of %rbp.
asm(R"(
    .pushsection .text
    .globl linkpy_uq_lazy
    .type linkpy_uq_lazy, @function
linkpy_uq_lazy:
    .cfi_startproc
    push %rbp
    .cfi_def_cfa_offset 16
    .cfi_offset %rbp, -16
    mov %rsp, %rbp
    .cfi_def_cfa_register %rbp
    sub $192, %rsp
    mov %rdi, 0(%rsp)
    mov %rsi, 8(%rsp)
    mov %rdx, 16(%rsp)
    mov %rcx, 24(%rsp)
    mov %r8, 32(%rsp)
    mov %r9, 40(%rsp)
    mov %rax, 48(%rsp)
    movaps %xmm0, 64(%rsp)
    movaps %xmm1, 80(%rsp)
    movaps %xmm2, 96(%rsp)
    movaps %xmm3, 112(%rsp)
    movaps %xmm4, 128(%rsp)
    movaps %xmm5, 144(%rsp)
    movaps %xmm6, 160(%rsp)
    movaps %xmm7, 176(%rsp)
    mov %r11, %rdi
    call linkpy_uq_lazy_bind
    mov %rax, %r11
    mov 0(%rsp), %rdi
    mov 8(%rsp), %rsi
    mov 16(%rsp), %rdx
    mov 24(%rsp), %rcx
    mov 32(%rsp), %r8
    mov 40(%rsp), %r9
    mov 48(%rsp), %rax
    movaps 64(%rsp), %xmm0
    movaps 80(%rsp), %xmm1
    movaps 96(%rsp), %xmm2
    movaps 112(%rsp), %xmm3
    movaps 128(%rsp), %xmm4
    movaps 144(%rsp), %xmm5
    movaps 160(%rsp), %xmm6
    movaps 176(%rsp), %xmm7
    leave
    .cfi_def_cfa %rsp, 8
    jmp *%r11
    .cfi_endproc
    .size linkpy_uq_lazy, .-linkpy_uq_lazy
    .popsection
)");

void fail(const Function &f, const std::string &what)
{
    std::fprintf(stderr, "linkpy: ERROR: %s.%s: %s\n", f.module, f.name, what.c_str());
    std::abort();
}

namespace {

// Whether f is in the library lib names. Takes the loader's lock (dladdr1).
bool in_lib(const Function &f, const link_map *lib)
{
    Dl_info info;
    link_map *in = nullptr;
    return dladdr1(f.fn, &info, reinterpret_cast<void **>(&in), RTLD_DL_LINKMAP) && in == lib;
}

// f(d) for each Deferred in lib, under its own lock only, which a bind holds
// while it takes the loader's (Deferred); deferred_mutex just to step through
// the list, which only grows. Whether it is in lib outside its lock: fs and n
// do not change once it is in the list. No allocation.
template <typename F>
void each_deferred(const link_map *lib, F f)
{
    std::list<Deferred>::iterator d;
    {
        std::lock_guard lock(deferred_mutex);
        d = deferred.begin();
    }
    for (;;)
    {
        {
            std::lock_guard lock(deferred_mutex);
            if (d == deferred.end())
                return;
        }
        if (d->n > 0 && in_lib(d->fs[0], lib))
        {
            std::lock_guard lock(d->m);
            f(*d);
        }
        std::lock_guard lock(deferred_mutex);
        ++d;
    }
}

// A failed bind's text, as linkpy_uq_bind_pending reports it. Under d.m.
void write_failure(const Deferred &d, char *buf, size_t n)
{
    if (n && d.report)
        std::snprintf(buf, n, "%.*s", static_cast<int>(d.what.find_last_not_of('\n') + 1), d.what.c_str());
    else if (n)
        std::snprintf(buf, n, "linkpy: ERROR: %s.%s: %s", d.fs[d.bad].module, d.fs[d.bad].name,
                      d.what.c_str());
}

} // namespace

extern "C" {

int linkpy_uq_bind_pending(char *buf, size_t n)
{
    // Each bind under its own lock only (Deferred).
    std::vector<Deferred *> all;
    try
    {
        std::lock_guard lock(deferred_mutex);
        for (Deferred &d : deferred)
            all.push_back(&d);
    }
    // No function to name yet: the line names this one.
    catch (const std::bad_alloc &)
    {
        if (n)
            std::snprintf(buf, n, "linkpy: ERROR: linkpy_uq_bind_pending: "
                                  "out of memory listing the libraries to bind");
        return 1;
    }
    catch (...)
    {
        if (n)
            std::snprintf(buf, n, "linkpy: ERROR: linkpy_uq_bind_pending: "
                                  "cannot list the libraries to bind");
        return 1;
    }
    int failed = 0;
    for (Deferred *d : all)
    {
        std::lock_guard lock(d->m);
        run_bind(*d, "load");
        // The first is the one reported; the others are dropped, as a host
        // refuses on the first.
        if (std::exchange(d->unreported, false) && !failed)
        {
            failed = 1;
            write_failure(*d, buf, n);
        }
    }
    return failed;
}

int linkpy_uq_bind_pending_for(void *h, char *buf, size_t n)
{
    link_map *lib = nullptr;
    if (dlinfo(h, RTLD_DI_LINKMAP, &lib) != 0)
    {
        if (n)
            std::snprintf(buf, n, "linkpy: ERROR: linkpy_uq_bind_pending_for: not a library handle");
        return 1;
    }
    int failed = 0;
    each_deferred(lib, [&](Deferred &d) {
        // A host's own refusal (linkpy_uq_refuse) is the host's to report.
        if (d.refused)
            return;
        run_bind(d, "load");
        if (d.state == Deferred::Failed)
        {
            d.unreported = false;
            if (!failed)
                write_failure(d, buf, n);
            failed = 1;
        }
    });
    return failed;
}

void linkpy_uq_refuse(void *h, const char *why)
{
    link_map *lib = nullptr;
    if (dlinfo(h, RTLD_DI_LINKMAP, &lib) != 0)
        return;
    // Its pending binds first: one in flight holds d.m, so it has installed
    // its closures by the time this takes it, and one not yet begun finds
    // the library Failed and installs none.
    each_deferred(lib, [&](Deferred &d) {
        if (d.state == Deferred::Pending)
        {
            d.state = Deferred::Failed;
            d.refused = true;
            try
            {
                d.what = why ? why : "";
            }
            catch (...)
            {
            }
        }
    });
    // Then the bound ones: a snapshot, as a bind installs closures holding
    // functions_mutex under the loader's lock, which dladdr1 takes. why for
    // the process's life, as the Functions.
    try
    {
        const char *kept = strdup(why ? why : "");
        std::vector<Function *> bound;
        {
            std::lock_guard lock(functions_mutex);
            bound = functions;
        }
        for (Function *f : bound)
            if (kept && in_lib(*f, lib))
                __atomic_store_n(&f->refused, kept, __ATOMIC_RELEASE);
    }
    catch (const std::bad_alloc &)
    {
    }
}

Function *const *linkpy_uq_functions(size_t *n)
{
    std::lock_guard lock(functions_mutex);
    *n = functions.size();
    return functions.data();
}

size_t linkpy_uq_functions_copy(Function **out, size_t n)
{
    std::lock_guard lock(functions_mutex);
    std::copy_n(functions.begin(), std::min(n, functions.size()), out);
    return functions.size();
}

void linkpy_uq_host_enter() { host_armed = true; }
void linkpy_uq_host_leave() { host_armed = false; }

int linkpy_uq_in_host_call()
{
    bool armed = host_armed;
    host_armed = false;
    return armed;
}

void linkpy_uq_set_error(const char *msg)
{
    if (error_pending)
        return;
    try
    {
        error_text = msg ? msg : "";
        error_pending = true;
    }
    catch (const std::bad_alloc &)
    {
        // Pending with no text: the host still raises.
        error_text.clear();
        error_pending = true;
    }
}

int linkpy_uq_take_error(char *buf, size_t n)
{
    if (!error_pending)
        return 0;
    if (n)
    {
        size_t len = std::min(error_text.size(), n - 1);
        std::memcpy(buf, error_text.data(), len);
        buf[len] = '\0';
    }
    error_pending = false;
    error_text.clear();
    return 1;
}

} // extern "C"

} // namespace linkpy::uq
