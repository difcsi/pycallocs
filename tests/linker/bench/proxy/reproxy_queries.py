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

text = "\n".join(out) + "\n"
sys.stdout.write(text)
if "--expect" in sys.argv:
    want = open(sys.argv[sys.argv.index("--expect") + 1]).read()
    if text != want:
        sys.stdout.writelines(difflib.unified_diff(want.splitlines(True), text.splitlines(True), "expected", "actual"))
        sys.exit(1)
