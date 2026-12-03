"""walk_py.py's traversal on the tests/ fixture bintree (Alaska-transformed,
nodes are Alaska handles), loaded the way the test suite loads it (elflib).
usage: walk_elflib.py NODES PASSES MODE  (run in a tests/py test's environment, cwd = a tests/py test
directory: elflib searches ./ first)"""
import sys, os, ctypes, random, time
from pyc_testlib import add_libs
add_libs("bintree")
from elflib import bintree
D = os.environ.get('PROXY_BENCH_LIB') or os.path.dirname(os.path.abspath(__file__))   # holds pcount_py.so
N, P, mode = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
vals = list(range(N)); random.Random(1).shuffle(vals)
root = bintree.bintree(vals[0])
for v in vals[1:]: bintree.bst_insert(root, v)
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
print(f'walk alaska {mode}: per node visit instr {(I.value-i0)/v:.0f} cycles {(C.value-c0)/v:.0f} ns {(t1-t0)/v:.1f} heap_queries {((hq.value if hq else 0)-q0)/v:.2f}  (N={N}, passes={P})', flush=True)
