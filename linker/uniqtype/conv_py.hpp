#pragma once
#include <Python.h>
#include "uqcore.hpp"

// C values <-> Python objects, by the TypeInfo the core read from liballocs:
// the uniqtype mode's counterpart of the JIT path's PyObject_to_T /
// T_to_PyObject (common/pycpputils.hpp), with the same mapping. Both run
// under the GIL and throw nothing.

namespace linkpy::uq::py {

// The TypeInfo field this binary's converter keeps its per-type state in:
// &TypeInfo::lang in a callee runtime (the default), &TypeInfo::host in a
// host module, set before its first conversion. Hidden, as the rest: each
// binary linking this has its own.
extern void *TypeInfo::*state;

// The C value at src as a new reference, or NULL with a Python error set.
// A NULL char * or pointer is None, another pointer a pycallocs proxy, a
// struct a types.SimpleNamespace, a char[N] a bytes of length N.
PyObject *to_py(const TypeInfo &t, const void *src);
// o into the C value at dst (t.size bytes), or false with a Python error
// set. A CharPtr is o's UTF-8, owned by o, so only for an argument o
// outlives (a host's call); None is NULL. A pointer is a pycallocs proxy's
// address, a TypeError if o is not one. A struct is read attribute by
// attribute; a char * member is refused, as its string would not outlive
// the call. A char[N] member takes a bytes or bytearray of at most N bytes.
bool from_py(PyObject *o, const TypeInfo &t, void *dst);
// The Python error set, its message now "linkpy: <prefix><message>" (the
// message's own leading "linkpy: " dropped), as an exception of its type: a
// field's or an argument's name before what failed in it, as conv_lua does.
// One whose type takes no single message is left as it was.
void prefix_error(const char *prefix);

} // namespace linkpy::uq::py
