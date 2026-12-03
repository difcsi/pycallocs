"""Python-side micro-benchmarks for the by-reference route.
Run by proxy_bench.py with the build's ${PYTHON} in the by-reference route's
environment (cross_bench_lua_py_ref without its auditor, PYTHONPATH reaching
the allocs extension), cwd = the route's work dir (points.so is there).
SHAPES_DIR names the directory of shapes.py, PROXY_BENCH_LIB the one holding
pcount_py.so (<build>/bench/proxy).
usage: micro_py.py OP[,OP...] N [REPS]  -> 'micro OP: <ns>/iter' (median of REPS)
The object comes from points.so's new_point through ctypes, so C owns it and
no proxy's death can free it."""
import sys, time, ctypes, statistics, types, os
sys.path.insert(0, os.environ.get('SHAPES_DIR', '.'))
import allocs
from shapes import describe
lib = ctypes.CDLL('./points.so')
lib.new_point.restype = ctypes.c_void_p
lib.new_point.argtypes = [ctypes.c_int, ctypes.c_int]
addr = lib.new_point(3, 4)
pfa = allocs.proxy_from_address
alive = pfa(addr)                      # kept alive only for *_hit / proxy ops
assert alive.x == 3 and alive.y == 4, (alive.x, alive.y)
ns = types.SimpleNamespace(); ns.x = 3; ns.y = 4
NS = types.SimpleNamespace
idf = id
def mk(op):
    global alive
    # each returns a function running the op n times
    if op == 'empty':
        def f(n):
            for _ in range(n): pass
    elif op == 'call_id':            # baseline: call a METH_O builtin on the int
        def f(n, a=addr, g=idf):
            for _ in range(n): g(a)
    elif op == 'getx_ns':
        def f(n, p=ns):
            for _ in range(n): p.x
    elif op == 'getx_proxy':
        def f(n, p=alive):
            for _ in range(n): p.x
    elif op == 'sum_ns':
        def f(n, p=ns):
            for _ in range(n): p.x + p.y
    elif op == 'sum_proxy':
        def f(n, p=alive):
            for _ in range(n): p.x + p.y
    elif op == 'describe_ns':
        def f(n, p=ns, d=describe):
            for _ in range(n): d(p)
    elif op == 'describe_proxy':
        def f(n, p=alive, d=describe):
            for _ in range(n): d(p)
    elif op == 'make_ns':            # by-value analog: a namespace with two int fields
        def f(n, C=NS):
            for _ in range(n):
                o = C(); o.x = 3; o.y = 4
    elif op == 'make_ns_describe':
        def f(n, C=NS, d=describe):
            for _ in range(n):
                o = C(); o.x = 3; o.y = 4; d(o)
    elif op == 'pfa_hit':            # another proxy of the object is alive
        def f(n, a=addr, g=pfa):
            for _ in range(n): g(a)
    elif op in ('pfa_fresh', 'pfa_fresh_describe'):
        alive = None                 # no other proxy: create + destroy each time
        if op == 'pfa_fresh':
            def f(n, a=addr, g=pfa):
                for _ in range(n): g(a)
        else:
            def f(n, a=addr, g=pfa, d=describe):
                for _ in range(n): d(g(a))
    elif op in ('pfa_cycle1000', 'pfa_hit1000'):
        # 1000 distinct C-owned points, proxied round-robin: each proxy dies
        # before its address comes round again (re-proxy with colder caches);
        # *_hit1000 keeps a proxy of each alive (lookups only).
        addrs = [lib.new_point(i, i) for i in range(1000)]
        keep = [pfa(a) for a in addrs] if op == 'pfa_hit1000' else None
        def f(n, A=addrs, g=pfa, K=keep):
            for i in range(n): g(A[i % 1000])
    else:
        raise SystemExit('unknown op ' + op)
    return f

# In-process counters: user instructions/cycles (pcount.so) and liballocs'
# heap-case query counter, read around f(n1) and f(n2); per iteration is the
# difference over n2 - n1, so the measuring overhead cancels.
pc = ctypes.CDLL(os.path.join(os.environ.get('PROXY_BENCH_LIB') or os.path.dirname(os.path.abspath(__file__)), 'pcount_py.so'))
assert pc.pc_init() == 0, 'perf_event_open failed'
_i = ctypes.c_uint64(); _c = ctypes.c_uint64()
try:
    hq = ctypes.c_ulong.in_dll(ctypes.CDLL(None), '__liballocs_hit_heap_case')
except ValueError:
    hq = None
def counts(f, n):
    q0 = hq.value if hq else 0
    t0 = time.process_time_ns(); pc.pc_read(ctypes.byref(_i), ctypes.byref(_c)); i0, c0 = _i.value, _c.value
    f(n)
    pc.pc_read(ctypes.byref(_i), ctypes.byref(_c)); t1 = time.process_time_ns()
    return _i.value - i0, _c.value - c0, t1 - t0, (hq.value if hq else 0) - q0
ops = sys.argv[1].split(','); n = int(sys.argv[2]); reps = int(sys.argv[3]) if len(sys.argv) > 3 else 5
n1 = max(n // 10, 1)
for op in ops:
    f = mk(op); f(min(n, 1000))
    rows = []
    for _ in range(reps):
        a1 = counts(f, n1); a2 = counts(f, n)
        rows.append([(y - x) / (n - n1) for x, y in zip(a1, a2)])
    med = [statistics.median(r[j] for r in rows) for j in range(4)]
    mn = [min(r[j] for r in rows) for j in range(4)]
    print(f'micro {op}: {med[2]:.1f} ns/iter (min {mn[2]:.1f}) instr {med[0]:.0f} cycles {med[1]:.0f} (min {mn[1]:.0f}) queries {med[3]:.2f} n={n} reps={reps}', flush=True)
