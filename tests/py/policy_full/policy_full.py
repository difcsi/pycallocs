import ctypes
cb = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_void_p)(lambda t, f: None)
reg = ctypes.CDLL(None).__liballocs_register_gc_policy
while reg(cb, cb) > 0: pass          # take every slot
try:
    import allocs
    print("imported")
except ImportError as e:
    print(e)
