#pragma once
#include <cstddef>
#include <string>
#include <vector>
#include <ffi.h>

// The uniqtype mode's VM-neutral core, linked statically into each callee
// runtime: a stub function's type from liballocs, read into TypeInfos the
// converters walk, checked against what LinkPy can marshal, and its call made
// a libffi closure in the function's slot. Errors come back as text, without
// the "linkpy: ERROR:" prefix the caller adds. resolve, type_info and
// cross_reject can throw std::bad_alloc; the C ABI functions throw nothing.

struct uniqtype;

namespace linkpy::uq {

enum class Kind { Void, Bool, SInt, UInt, Float, CharPtr, Pointer, Struct, CharArray, Unsupported };

struct TypeInfo;
struct Member { const char *name; unsigned offset; const TypeInfo *type; };
struct TypeInfo
{
    Kind kind;
    unsigned size;
    const struct uniqtype *t;
    // Struct: bytes its own members do not cover (zeroed on the way into C);
    // a nested struct member carries its own flag.
    bool has_padding = false;
    std::vector<Member> members; // Struct
    unsigned length = 0;         // CharArray: N
    std::string why;             // Unsupported: e.g. "union hw", "bit-field x", "array of float"
    // Per-type state of a language's converter, e.g. a Struct's interned
    // member names. lang is only the callee runtime's that made this
    // TypeInfo; host is only the host module's (one host language per
    // process). A converter library linked into both roles (conv_py, and
    // conv_lua in time) picks its field per binary: conv_py.hpp's state.
    mutable void *lang = nullptr;
    mutable void *host = nullptr;
};

// Cached per uniqtype, never null. Pointer and CharPtr do not describe their
// pointee: a by-reference value crosses as an address.
const TypeInfo *type_info(const struct uniqtype *t);

struct Function
{
    const char *name, *module;
    void *fn;
    void **slot;
    const struct uniqtype *type = nullptr;
    const TypeInfo *ret = nullptr;
    std::vector<const TypeInfo *> params;
    ffi_cif cif;
    std::vector<ffi_type *> arg_ffi;
    ffi_type *ret_ffi = nullptr;
    void *lang = nullptr; // the callee runtime's per-function state, only its
    // Set by linkpy_uq_refuse, read atomically: why a host refused the
    // function's library. A callee runtime's handler then fails the call.
    const char *refused = nullptr;
};

// liballocs lookup + TypeInfo + admissibility + ffi_cif. "" or the error text.
// Called again, it frees the ffi_types of the first call, so never after
// install_closure: the closure's cif points at them.
std::string resolve(Function &f);
// Whether f.fn is a stub as pystubgen --uniqtype writes it: an optional
// endbr64, then jmp *rel32(%rip) through f.slot. Its naked function with
// optimize("O1") is the compiler's to lay out, and a prologue or another jump
// would bypass the closure. "" or the error text.
std::string check_stub(const Function &f);
// What a cross-language call adds: a Pointer param needs cross_byref. "" or
// the error text, which names the function itself (the auditor's wording).
std::string cross_reject(const Function &f, bool cross_byref);

using Handler = void (*)(ffi_cif *, void *ret, void **args, void *user);
// A closure calling h with &f as its user data into *f.slot, and f into the
// registry (linkpy_uq_functions). f must outlive the process's calls.
bool install_closure(Function &f, Handler h);
// The directory of the library holding f.fn, "" on failure.
std::string init_lib_dir(const Function &f);
// That library's file name as it was loaded, "" on failure.
std::string lib_name(const Function &f);

// Whether the liballocs runtime (the preload) is up, rather than absent or
// only its dummyweaks.
bool liballocs_live();
// The preload's path, for the text that asks for it.
const char *liballocs_preload();
// Whether a dlopen() is loading the library whose constructor asks, rather
// than ld.so starting the process. A refusal there is not the constructor's
// to make with exit(1): the loader, a host above all, refuses it
// (linkpy_uq_bind_pending).
bool in_dlopen();
// A test hook: with LINKPY_UQ_FORCE_LAZY=1 a dlopen()ed library takes the
// lazy fallback (defer) though liballocs typed it, so the tests reach that
// path on a liballocs that types every library at load. Read once.
bool force_lazy();

// A dlopen()ed stub library is bound by bind(fs, n, bad, refusing), once,
// under the library's own lock. bind returns "" with every slot filled, or
// what failed for fs[bad], or with bad = n a report of whole lines naming
// what failed itself (the link-time check's, whose closing line says
// "refusing to <refusing> <library>": "load" when the bind is the load's,
// "call into" when a first call makes it), without aborting. A failure is kept for
// linkpy_uq_bind_pending to report, and fs' slots stay on the lazy thunks the
// init file put there, so a call through them fails, as a refused load would
// have. fs must outlive the process's calls. Both false if out of memory.
using LazyBind = std::string (*)(Function *fs, std::size_t n, std::size_t &bad, const char *refusing);
// liballocs has typed the library (it hears of a dlopen()ed one before its
// constructors run): bind now.
bool bind_now(Function *fs, std::size_t n, LazyBind bind);
// It has not: the thunks bind at linkpy_uq_bind_pending or the first call
// through any of them, as a PLT does. A degraded path, so it warns.
bool defer(Function *fs, std::size_t n, LazyBind bind);

// "linkpy: ERROR: <module>.<name>: <what>" on stderr, then abort().
[[noreturn]] void fail(const Function &f, const std::string &what);

// The C ABI a host module reaches with dlsym on the libinit.so handle. A host
// VM calls host_enter just before its ffi_call of a stub and host_leave after.
// A callee runtime's handler calls in_host_call at entry, once, and keeps the
// answer: 1 means its caller is the host, so on an error it leaves the text
// with set_error for the host to raise, rather than abort. A closure entered
// under it (the callee calling C calling another stub) gets 0: its caller is
// C. All of this is per thread.
#define LINKPY_UQ_API __attribute__((visibility("default")))
extern "C" {
// Every Function with a closure installed, in installation order. The array
// is valid until the next install_closure.
LINKPY_UQ_API Function *const *linkpy_uq_functions(size_t *n);
// The same, copied under the registry's lock into out, at most n of them:
// for a host, which another thread's dlopen may race. Returns how many
// there are, which may be more than n; out may be null when n is 0.
LINKPY_UQ_API size_t linkpy_uq_functions_copy(Function **out, size_t n);
// Arms the next closure entry as the host's.
LINKPY_UQ_API void linkpy_uq_host_enter();
// Disarms it, in case no closure entry took it.
LINKPY_UQ_API void linkpy_uq_host_leave();
// Call at handler entry: 1 once if the host armed this entry, then 0.
LINKPY_UQ_API int linkpy_uq_in_host_call();
// Copies msg, "<module>.<name>: <what>" from a callee runtime; the host
// adds "linkpy: ERROR: " when it reports it. An error already pending is
// kept (the first is the cause).
LINKPY_UQ_API void linkpy_uq_set_error(const char *msg);
// 1 and the message, truncated to n - 1 bytes, if one was pending: still
// "<module>.<name>: <what>", without the "linkpy: ERROR: " the host adds.
LINKPY_UQ_API int linkpy_uq_take_error(char *buf, size_t n);
// Defined by each callee runtime, not the core: "python" or "lua". A host
// module refuses a library of its own language, whose runtime would bring
// a second interpreter (the auditor's same-language refusal).
LINKPY_UQ_API const char *linkpy_uq_callee_lang();
// Runs every deferred bind still pending (dlopen: defer), as a host does
// right after loading a library, and reports a dlopen()ed library's failed
// bind (bind_now's too). 0 if all succeeded; 1 if one failed, with
// the text to report as is in buf, truncated to n - 1 bytes: a C host
// writes it to stderr, a VM host raises it. It is "linkpy: ERROR:
// <module>.<name>: <what>", or a failed link-time check's report
// (check_failure's text but the last newline: its "linkpy: " lines, after
// the interpreter's own stderr when the check could not finish), or, if the
// libraries cannot be listed, "linkpy: ERROR: linkpy_uq_bind_pending:
// <what>". As a refused load, calls into a failed library abort. A failure
// is reported once.
LINKPY_UQ_API int linkpy_uq_bind_pending(char *buf, size_t n);
// The same for the library h (a dlopen handle) names only, as a host does
// with the library it registers: its pending binds run, and a failed one's
// text is in buf even if it was reported before, so a second register of a
// refused library is refused again. A host's own refusal (linkpy_uq_refuse)
// is not reported. 1 with "linkpy: ERROR: linkpy_uq_bind_pending_for: ..."
// if h is not a library handle.
LINKPY_UQ_API int linkpy_uq_bind_pending_for(void *h, char *buf, size_t n);
// For a host that refuses the library h (a dlopen handle) names, above all
// one of its own language: a call from C into it then aborts, as fail()
// names the function, with why, rather than start the runtime's VM. Its
// binds still pending fail with why (the lazy thunks), and a function bound
// already (a library liballocs typed in its constructor) gets why as its
// refused, which the callee runtime's handler checks.
LINKPY_UQ_API void linkpy_uq_refuse(void *h, const char *why);
// Not called from C: a lazy thunk jumps to it with %r11 = its slot, and the
// argument registers as the caller left them (uqcore.cpp).
LINKPY_UQ_API void linkpy_uq_lazy();
}

} // namespace linkpy::uq
