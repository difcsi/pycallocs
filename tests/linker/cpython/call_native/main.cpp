// call_native: the call a Python-host binding (linkpy_wrap_*) makes into
// native code. When the hosting Python exports _Py_CallNativeFromPython the
// call goes through it, so that a debugger stopped in the callee sees the
// Python caller; a Python without that entry point is called into directly.
// Either way the caller gets the callee's result and its exceptions.
//
// This program stands in for the hosting Python. Built twice: as it is, it
// exports a transition that counts its uses; with NO_TRANSITION it exports
// none.
#include <pycpputils.hpp>
#include <cstdio>
#include <stdexcept>
#include <string>

static int transitions;

#ifndef NO_TRANSITION
extern "C" __attribute__((visibility("default")))
void _Py_CallNativeFromPython(void (*thunk)(void *), void *env)
{
    ++transitions;
    thunk(env);
}
#endif

struct Point { int x; double y; };

static int failures;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

int main()
{
    int calls = 0;

    // A scalar result.
    int a = 6, b = 3;
    int quotient = linkpy::py::call_native([&] { ++calls; return a / b; });
    check(quotient == 2, "scalar result");

    // An aggregate returned by value.
    Point p = linkpy::py::call_native([&] { ++calls; return Point{7, 0.5}; });
    check(p.x == 7 && p.y == 0.5, "struct result");

    // No result; the callee's effect on the caller's variables is kept.
    int seen = 0;
    linkpy::py::call_native([&] { ++calls; seen = 42; });
    check(seen == 42, "void call ran");

    // An exception thrown by the callee reaches the caller's handler, with
    // its type and message, for both shapes of call.
    std::string caught;
    try
    {
        linkpy::py::call_native([&]() -> int { ++calls; throw std::runtime_error("from callee"); });
    }
    catch (const std::runtime_error &e)
    {
        caught = e.what();
    }
    check(caught == "from callee", "exception from a value call");

    caught.clear();
    try
    {
        linkpy::py::call_native([&] { ++calls; throw std::runtime_error("from void callee"); });
    }
    catch (const std::runtime_error &e)
    {
        caught = e.what();
    }
    check(caught == "from void callee", "exception from a void call");

    check(calls == 5, "each callee ran exactly once");
#ifndef NO_TRANSITION
    check(transitions == 5, "every call went through the transition");
#else
    check(transitions == 0, "no transition: called directly");
#endif

    std::printf("%s (%d calls, %d through a transition)\n",
                failures ? "FAILED" : "ok", calls, transitions);
    return failures ? 1 : 0;
}
