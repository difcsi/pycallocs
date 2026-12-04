import ctypes, difflib, sys, allocs
out = []
def emit(*a): out.append(" ".join(str(x) for x in a))
lib = ctypes.CDLL("./points.so")
lib.new_point.restype = ctypes.c_void_p
lib.new_point.argtypes = [ctypes.c_int, ctypes.c_int]
addr = lib.new_point(3, 4)
counter = ctypes.c_ulong.in_dll(ctypes.CDLL(None), "__liballocs_hit_heap_case")
N = 1000

def per_call(f):
    before = counter.value
    for _ in range(N): f()
    return (counter.value - before) / N

allocs.proxy_from_address(addr)  # warm up caches
emit("reproxy queries: %.2f" % per_call(lambda: allocs.proxy_from_address(addr)))
held = allocs.proxy_from_address(addr)
emit("live lookup queries: %.2f" % per_call(lambda: allocs.proxy_from_address(addr)))
emit("same proxy while alive:", allocs.proxy_from_address(addr) is held)
del held
p = allocs.proxy_from_address(addr)
emit("values after re-proxy:", p.x, p.y)
try:
    emit("interior address:", type(allocs.proxy_from_address(addr + 4)).__name__)
except Exception as e:
    emit("interior address: raised", type(e).__name__)
try:
    raise KeyError("probe")
except KeyError:
    x = allocs.proxy_from_address(addr); del x
    emit("exception kept across proxy death:", sys.exc_info()[0].__name__)

# A heap object of pointer type (ADDRESS kind) holding NULL: a calloc'd cell
# typed pointer-to-the-point's-type. Its getfrom gives None, which must not be
# registered as a base proxy (that read and wrote past None, unseen in an NDEBUG
# build; with asserts on, the second lookup would fail Proxy_Register_To_Dict's
# check that the key is new).
g = ctypes.CDLL(None)
for f, res, args in (("__liballocs_get_alloc_type", ctypes.c_void_p, [ctypes.c_void_p]),
                     ("__liballocs_get_or_create_address_type", ctypes.c_void_p, [ctypes.c_void_p]),
                     ("__liballocs_set_alloc_type", ctypes.c_void_p, [ctypes.c_void_p, ctypes.c_void_p]),
                     ("calloc", ctypes.c_void_p, [ctypes.c_size_t, ctypes.c_size_t])):
    getattr(g, f).restype = res; getattr(g, f).argtypes = args
cell = g.calloc(1, ctypes.sizeof(ctypes.c_void_p))
g.__liballocs_set_alloc_type(cell, g.__liballocs_get_or_create_address_type(g.__liballocs_get_alloc_type(addr)))
emit("pointer cell holding NULL:", [allocs.proxy_from_address(cell) for _ in range(3)])
p = allocs.proxy_from_address(addr)
emit("point after:", p.x, p.y)

text = "\n".join(out) + "\n"
sys.stdout.write(text)
if "--expect" in sys.argv:
    want = open(sys.argv[sys.argv.index("--expect") + 1]).read()
    if text != want:
        sys.stdout.writelines(difflib.unified_diff(want.splitlines(True), text.splitlines(True), "expected", "actual"))
        sys.exit(1)
