#pragma once
#include <Python.h>
#include "uqcore.hpp"

// C values <-> Python objects, by the TypeInfo the core read from liballocs:
// the uniqtype mode's counterpart of the JIT path's PyObject_to_T /
// T_to_PyObject (common/pycpputils.hpp), with the same mapping. Both run
// under the GIL and throw nothing.

namespace linkpy::uq::py {

// The C value at src as a new reference, or NULL with a Python error set.
// A NULL char * is None.
PyObject *to_py(const TypeInfo &t, const void *src);
// o into the C value at dst (t.size bytes), or false with a Python error
// set. A CharPtr is o's UTF-8, owned by o, so only for an argument o
// outlives (a host's call); None is NULL.
bool from_py(PyObject *o, const TypeInfo &t, void *dst);

} // namespace linkpy::uq::py
