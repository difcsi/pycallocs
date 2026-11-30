// call_native: the call a Lua-host binding (linkpy_wrap_*) makes into
// native code. When the hosting Lua exports lua_callnative the
// call goes through it, so that a debugger stopped in the callee sees the
// Lua caller; a Lua without that entry point is called into directly.
// Either way the caller gets the callee's result and its exceptions.
//
// This program stands in for the hosting Lua. Built twice: as it is, it
// exports a transition that counts its uses; with NO_TRANSITION it exports
// none.
#include <luacpputils.hpp>
#include <cstdio>
#include <stdexcept>
#include <string>

static int transitions;

#ifndef NO_TRANSITION
extern "C" __attribute__((visibility("default")))
void lua_callnative(lua_State *, void (*thunk)(void *), void *env)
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
    int quotient = linkpy::lua::call_native(nullptr, [&] { ++calls; return a / b; });
    check(quotient == 2, "scalar result");

    // An aggregate returned by value.
    Point p = linkpy::lua::call_native(nullptr, [&] { ++calls; return Point{7, 0.5}; });
    check(p.x == 7 && p.y == 0.5, "struct result");

    // No result; the callee's effect on the caller's variables is kept.
    int seen = 0;
    linkpy::lua::call_native(nullptr, [&] { ++calls; seen = 42; });
    check(seen == 42, "void call ran");

    // An exception thrown by the callee reaches the caller's handler, with
    // its type and message, for both shapes of call.
    std::string caught;
    try
    {
        linkpy::lua::call_native(nullptr, [&]() -> int { ++calls; throw std::runtime_error("from callee"); });
    }
    catch (const std::runtime_error &e)
    {
        caught = e.what();
    }
    check(caught == "from callee", "exception from a value call");

    caught.clear();
    try
    {
        linkpy::lua::call_native(nullptr, [&] { ++calls; throw std::runtime_error("from void callee"); });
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
