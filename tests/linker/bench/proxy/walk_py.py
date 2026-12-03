"""Re-proxying in a realistic loop: walk a C binary search tree from Python.
usage: walk_py.py LIB NODES PASSES MODE   (MODE fresh|kept)
The tree is built in C (bst_copy_node + bst_insert through ctypes), so C owns
every node. fresh: each node's proxy dies after its visit, so every pass
re-proxies every node. kept: a proxy of every node is held in a list, so the
pointer reads find a live base proxy. Prints per-visit user instructions,
cycles, ns and liballocs heap queries (in-process counters, second pass on)."""
import sys, os, ctypes, random, time
import allocs
D = os.environ.get('PROXY_BENCH_LIB') or os.path.dirname(os.path.abspath(__file__))   # holds pcount_py.so
libpath, N, P, mode = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
lib = ctypes.CDLL(libpath)
class BT(ctypes.Structure):
    _fields_ = [('val', ctypes.c_int), ('left', ctypes.c_void_p), ('right', ctypes.c_void_p)]
lib.bst_copy_node.restype = ctypes.c_void_p; lib.bst_copy_node.argtypes = [ctypes.c_void_p]
lib.bst_insert.argtypes = [ctypes.c_void_p, ctypes.c_int]
vals = list(range(N)); random.Random(1).shuffle(vals)
tmp = BT(vals[0], None, None)
root_addr = lib.bst_copy_node(ctypes.addressof(tmp))
for v in vals[1:]: lib.bst_insert(root_addr, v)
root = allocs.proxy_from_address(root_addr)
def walk(root):
    s = 0; c = 0; st = [root]
    while st:
        n = st.pop(); s += n.val; c += 1
        l = n.left; r = n.right
        if l is not None: st.append(l)
        if r is not None: st.append(r)
    return s, c
keep = None
if mode == 'kept':
    keep = []; st = [root]
    while st:
        n = st.pop(); keep.append(n)
        for x in (n.left, n.right):
            if x is not None: st.append(x)
s, c = walk(root); assert s == N * (N - 1) // 2 and c == N, (s, c)
pc = ctypes.CDLL(os.path.join(D, 'pcount_py.so')); assert pc.pc_init() == 0
try: hq = ctypes.c_ulong.in_dll(ctypes.CDLL(None), '__liballocs_hit_heap_case')
except ValueError: hq = None
I, C = ctypes.c_uint64(), ctypes.c_uint64()
q0 = hq.value if hq else 0; t0 = time.process_time_ns()
pc.pc_read(ctypes.byref(I), ctypes.byref(C)); i0, c0 = I.value, C.value
for _ in range(P): walk(root)
pc.pc_read(ctypes.byref(I), ctypes.byref(C)); t1 = time.process_time_ns()
v = P * N
print(f'walk {os.path.basename(os.path.dirname(libpath)) or "lib"} {mode}: per node visit instr {(I.value-i0)/v:.0f} cycles {(C.value-c0)/v:.0f} ns {(t1-t0)/v:.1f} heap_queries {((hq.value if hq else 0)-q0)/v:.2f}  (N={N}, passes={P})', flush=True)
