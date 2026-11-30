// What every linkstub.cpp with a Python side includes that is the same for
// every stub: Python's headers, the standard library, the marshaller's
// templates. linker/linkstub.cmake precompiles it (alone for a Python callee,
// with lua/linkstub_pch.hpp for a cross-language stub) with the JIT compile's
// own flags, and the build command pre-includes it (-include). Python.h comes
// first, as Python asks, since it sets feature macros the system headers read.
// Anything added to template.cpp / template_host_py.cpp's includes belongs here
// too; a header missing here is still parsed, only not ahead of time.
#include <Python.h>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#include <pycpputils.hpp>
