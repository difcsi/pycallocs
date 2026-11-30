// A C++ exception thrown below the .eh_frame-rules shim: the run-time unwinder
// follows the transition rules too, so it never visits the real native caller
// and this catch block is not reached.  Compare exc_split.cpp.
#include <cstdio>
#include <stdexcept>
extern "C" void shim_call(void (*fn)(void), void *P);
static void thrower() { throw std::runtime_error("from callee"); }
int main()
{
    try {
        shim_call(thrower, nullptr);
    } catch (const std::exception &e) {
        std::printf("caught across the shim: %s\n", e.what());
        return 0;
    }
    return 1;
}
