"""Loader for linkpy cross-language modules, Python-host side.

Run the host program under the CALLEE language's LD_AUDIT auditor with
LINKPY_HOST_LANG=python and HOST_TEMPLATE_PATH set; then:

    import linkpy
    mytest = linkpy.load("mytest")
    mytest.divide(6, 3)

load() dlopens the stub init library; the auditor redirects that load to the
JIT-compiled liblinkstub.so, whose constructor registers one Python module per
foreign scripting module (each backed by the callee VM embedded in the
linkstub, with the user's C header types as the by-value ABI pivot).

A uniqtype-mode init library (it defines linkpy_uniqtype_mode) loads as
itself, under the liballocs preload and no auditor: the _linkpy_uq extension
loads it and registers its modules instead, calling through the library's own
closures.
"""

import ctypes
import importlib
import sys

# path -> the linkstub's handle, or None for a uniqtype-mode library.
_handles = {}
# path -> the text of the ImportError its registration raised: a refused
# library is refused again, not half-registered. Each raise is a new
# ImportError, so the first one's traceback does not grow.
_refused = {}


def _register_uniqtype(path):
    """_linkpy_uq.register(path): the library's module names, or None if it
    is not a uniqtype-mode library or _linkpy_uq is not on the path. It opens
    the library RTLD_LOCAL and makes it global only once it accepted it, so a
    refused one exports nothing over this interpreter. A _linkpy_uq that is
    there but does not import raises, as does a library that does not load
    (OSError, not kept: it may load later)."""
    try:
        import _linkpy_uq
    except ImportError as e:
        if isinstance(e, ModuleNotFoundError) and e.name == "_linkpy_uq":
            return None
        raise ImportError(f"linkpy: _linkpy_uq is there but does not import: {e}") from e
    try:
        return _linkpy_uq.register(path)
    except ImportError as e:
        _refused[path] = str(e)
        raise


def load(name, path="./libinit.so"):
    """Return the foreign module `name` provided by the init library `path`."""
    if path in _refused:
        raise ImportError(_refused[path])
    if path not in _handles and _register_uniqtype(path) is not None:
        _handles[path] = None
    if path not in _handles:
        # RTLD_GLOBAL: the linkstub's dependency (the callee VM's library) must
        # be globally visible so extensions the callee VM dlopens later resolve
        # their VM symbols -- e.g. luaproxy.so resolving lua_* on the
        # by-reference path. Keeping the handle keeps the linkstub (and its
        # embedded VM) loaded.
        lib = ctypes.CDLL(path, mode=ctypes.RTLD_GLOBAL)
        if hasattr(lib, "linkpy_uniqtype_mode"):
            _refused[path] = (
                f"linkpy: {path} is a uniqtype-mode stub library, and its host "
                "module _linkpy_uq is not importable (is it on PYTHONPATH?)")
            raise ImportError(_refused[path])
        _handles[path] = lib
    if name not in sys.modules and _handles[path] is None:
        raise ImportError(f"linkpy: '{name}' is not a module of {path}")
    if name not in sys.modules:
        # Without the auditor the real (abort-stub) libinit.so loads fine but
        # registers nothing -- the likeliest cause of landing here.
        raise ImportError(
            f"linkpy: '{name}' was not registered by {path} (is LD_AUDIT set "
            "to the callee auditor, with LINKPY_HOST_LANG=python and "
            "HOST_TEMPLATE_PATH?)")
    return importlib.import_module(name)
