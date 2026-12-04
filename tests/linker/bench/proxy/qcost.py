"""Run qcost.so loops (cwd = the by-reference route's work dir, its environment); per-call
user instructions/cycles and heap queries, by difference of n1 and n2 loops."""
import ctypes, os, statistics
D = os.environ.get('PROXY_BENCH_LIB') or os.path.dirname(os.path.abspath(__file__))   # holds pcount_py.so and qcost.so
pc = ctypes.CDLL(os.path.join(D, 'pcount_py.so')); assert pc.pc_init() == 0
q = ctypes.CDLL(os.path.join(D, 'qcost.so'))
lib = ctypes.CDLL('./points.so'); lib.new_point.restype = ctypes.c_void_p
lib.new_point.argtypes = [ctypes.c_int, ctypes.c_int]
p = ctypes.c_void_p(lib.new_point(3, 4))
hq = ctypes.c_ulong.in_dll(ctypes.CDLL(None), '__liballocs_hit_heap_case')
I, C = ctypes.c_uint64(), ctypes.c_uint64()
def meas(fn, args, n):
    q0 = hq.value; pc.pc_read(ctypes.byref(I), ctypes.byref(C)); i0, c0 = I.value, C.value
    fn(*args, ctypes.c_long(n))
    pc.pc_read(ctypes.byref(I), ctypes.byref(C)); return I.value - i0, C.value - c0, hq.value - q0
for name, args in (('q_empty', (p,)), ('q_alloc_info', (p,)), ('q_alloc_info_sized', (p,)),
                   ('q_attach_detach', (p,)), ('q_getenv', ())):
    fn = getattr(q, name); fn(*args, ctypes.c_long(1000)); rows = []
    for _ in range(7):
        a = meas(fn, args, 100000); b = meas(fn, args, 1100000)
        rows.append([(y - x) / 1e6 for x, y in zip(a, b)])
    m = [statistics.median(r[j] for r in rows) for j in range(3)]
    print(f'qcost {name}: instr {m[0]:.0f} cycles {m[1]:.0f} queries {m[2]:.2f}', flush=True)
print('environ entries:', len(os.environ))
