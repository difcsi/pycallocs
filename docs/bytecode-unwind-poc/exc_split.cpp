// A C++ exception thrown below the split-view shim must reach the wrapper's
// catch block, exactly as if the shim were an ordinary function.
#include <cstdio>
#include <stdexcept>
extern "C" void linkpy_transition(void (*thunk)(void *), void *env, void *P);
static void thrower(void *) { throw std::runtime_error("from callee"); }
int main()
{
    try {
        linkpy_transition(thrower, nullptr, nullptr);
    } catch (const std::exception &e) {
        std::printf("caught across the shim: %s\n", e.what());
        return 0;
    }
    return 1;
}
