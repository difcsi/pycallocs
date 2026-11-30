// Does a try/catch in the wrapper still work when the call site carries the
// transition rules?  (As in linkpy's generated linkpy_wrap_* functions.)
#include <cstdio>
#include <stdexcept>
#include "cfi_gen.h"   /* PY_SHIM_TLSVAR_CFI_ASM */
__thread void *volatile pyshim_frame;
__attribute__((noinline)) void thrower(int x) { if (x) throw std::runtime_error("from callee"); }
__attribute__((noinline)) int wrapper(int x)
{
    try {
        pyshim_frame = nullptr;
        __asm__ volatile(".cfi_remember_state\n" PY_SHIM_TLSVAR_CFI_ASM);
        thrower(x);
        __asm__ volatile(".cfi_restore_state");
        return 0;
    } catch (const std::exception &e) {
        std::printf("caught in wrapper: %s\n", e.what());
        return 1;
    }
}
__attribute__((noinline)) int outer(int x)
{
    // No handler in wrapper2: the exception must cross the transition frame.
    extern int wrapper2(int);
    try { return wrapper2(x); } catch (...) { std::printf("caught in outer\n"); return 2; }
}
__attribute__((noinline)) int wrapper2(int x)
{
    pyshim_frame = nullptr;
    __asm__ volatile(".cfi_remember_state\n" PY_SHIM_TLSVAR_CFI_ASM);
    thrower(x);
    __asm__ volatile(".cfi_restore_state");
    return 0;
}
int main(int argc, char **) { std::printf("-> %d\n", wrapper(argc)); std::fflush(stdout); std::printf("-> %d\n", outer(argc)); }
