#!/usr/bin/env python3
"""measure.py [--build DIR] [--runs R] [--calls N] [--wall auto|yes|no] [--routes a,b]
              [--only per-call|startup] [--perf PATH]

Uniqtype mode against the JIT path, per route (c-py, c-lua, py-lua, lua-py),
both under the liballocs preload (the JIT tests run without it; the
uniqtype twins need it, so it is added to the JIT side). Prints markdown.

- Per call: instructions:u of the whole process (perf stat, LD_PRELOAD on the
  inferior only) at N and 2N calls; (count at 2N - count at N) / N, the median
  over R runs, with min and max. Shapes: divide (two ints in, a float out) and
  a struct shape per route. bench_structs' main runs five shapes per round, so
  its figure is the round (take 64 KiB, take 100 B, give 64 KiB, give 0, ask).
  The VM-hosted routes run a driver written here (one shape a run) and a
  "loop" row: the same loop calling a same-VM function, to subtract.
- Start-up: the same programs at one call (VM hosts: their 1000 warm-up calls
  too). Cold = an empty LINKPY_CACHE_DIR (the JIT path compiles its linkstub,
  in a child perf also counts; the uniqtype mode redoes its link-time check),
  warm = the cache left by the cold run. instructions:u always; wall ms only
  when the 1-minute load average is 2 or less (--wall auto), as other work on
  the machine makes the clock meaningless.

Runs the build's own tests (ctest --show-only) with their environment and
working directory, so the build must be configured -DLINKPY_UNIQTYPE=ON with
Lua and -DLINKPY_BYREF_TESTS=ON. Extra environment for the tests the way
ctest-uq.sh gives it (META_BASE, PYTHONPATH) is taken from the caller.
"""
import argparse, json, os, shutil, statistics, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
BENCHLOOP = os.path.join(HERE, '..', 'bench', 'lua_py')
PERF = os.path.expanduser('~/opt/perf-deb/root/usr/lib/linux-tools-5.15.0-144/perf')

PY_DRIVER = r'''
import os, linkpy
n = int(os.environ["LINKPY_BENCH_CALLS"])
shape, lib = os.environ["UQ_SHAPE"], os.environ["UQ_LIB"]
if shape == "divide":
    f = linkpy.load(lib).divide if lib else (lambda a, b: a / b)
    for _ in range(1000): r = f(6, 3)
    for _ in range(n): r = f(6, 3)
    ok = abs(r - 2.0) < 1e-6
else:
    if lib:
        m = linkpy.load(lib)
        f, p = m.describe, m.make_point(3, 4)
    else:
        f, p = (lambda p: p.x + p.y), type("P", (), {"x": 3, "y": 4})()
    for _ in range(1000): r = f(p)
    for _ in range(n): r = f(p)
    ok = r == 7
raise SystemExit(0 if ok else 1)
'''

LUA_DRIVER = r'''
package.path = os.getenv("UQ_BENCHLOOP") .. "/?.lua;" .. package.path
local bench = require("benchloop")
local shape, lib = os.getenv("UQ_SHAPE"), os.getenv("UQ_LIB")
local m
if lib ~= "" then m = require("linkpy").load(lib)
else m = { divide = function(a, b) return a / b end,
           describe = function(p) return p.x + p.y end } end
if shape == "divide" then bench.run2("divide", 2.0, m.divide, 6, 3)
else bench.run1("describe", 7, m.describe, {x = 3, y = 4}) end
os.exit(0)
'''


def load_tests(build):
    out = subprocess.check_output(['ctest', '--test-dir', build, '--show-only=json-v1'], text=True)
    tests = {}
    for t in json.loads(out)['tests']:
        env, wd = {}, None
        for p in t.get('properties', []):
            if p['name'] == 'ENVIRONMENT':
                env = dict(kv.split('=', 1) for kv in p['value'])
            elif p['name'] == 'WORKING_DIRECTORY':
                wd = p['value']
        tests[t['name']] = (t['command'], env, wd)
    return tests


class Runner:
    def __init__(self, args, tests, tmp):
        self.args, self.tests, self.tmp = args, tests, tmp
        uq = tests['python_bench_divide_uniqtype'][1]
        # The uniqtype twins' preload, given to the JIT side as well.
        self.preload = {k: uq[k] for k in ('LD_PRELOAD', 'LD_LIBRARY_PATH', 'GLIBC_TUNABLES')}
        self.py = os.path.join(tmp, 'driver.py')
        self.lua = os.path.join(tmp, 'driver.lua')
        open(self.py, 'w').write(PY_DRIVER)
        open(self.lua, 'w').write(LUA_DRIVER)

    def config(self, test, mode, driver=None, shape=None, lib=None):
        """(cmd, env, wd) of a test, its JIT side under the preload; a driver
        replaces a VM host's script."""
        cmd, env, wd = self.tests[test]
        env = dict(env)
        if mode == 'jit':
            # Into the test's own: each is a ':' list, the preload's first.
            for k, v in self.preload.items():
                have = env.get(k, '').split(':')
                env[k] = ':'.join([x for x in v.split(':') if x not in have] + [x for x in have if x])
        if driver:
            cmd = [cmd[0], self.py if driver == 'py' else self.lua]
            env.update(UQ_SHAPE=shape, UQ_LIB=lib or '', UQ_BENCHLOOP=os.path.abspath(BENCHLOOP))
        return cmd, env, wd

    def perf(self, cfg, calls, extra=None):
        cmd, env, wd = cfg
        env = dict(env, LINKPY_BENCH_CALLS=str(calls), **(extra or {}))
        base = dict(os.environ, TMPDIR=self.tmp)
        for k in ('LD_PRELOAD', 'LD_AUDIT'):
            base.pop(k, None)
        t0 = time.perf_counter()
        r = subprocess.run([self.args.perf, 'stat', '-x,', '-e', 'instructions:u', '--', 'env']
                           + ['%s=%s' % kv for kv in env.items()] + cmd,
                           cwd=wd, env=base, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        ms = (time.perf_counter() - t0) * 1e3
        lines = [l for l in r.stderr.splitlines() if 'instructions' in l]
        if r.returncode != 0 or not lines or not lines[-1].split(',')[0].isdigit():
            sys.stderr.write(r.stdout[-2000:] + r.stderr[-3000:])
            raise SystemExit('measure.py: %s failed (exit %d)' % (' '.join(cmd), r.returncode))
        return int(lines[-1].split(',')[0]), ms

    def per_call(self, cfg):
        n = self.args.calls
        self.perf(cfg, 1)  # the linkstub or check cache, warm
        per = []
        for _ in range(self.args.runs):
            a, _ = self.perf(cfg, n)
            b, _ = self.perf(cfg, 2 * n)
            per.append((b - a) / n)
        return statistics.median(per), min(per), max(per)

    def startup(self, cfg, wall):
        cache = os.path.join(self.tmp, 'cache')
        cold, warm = [], []
        for _ in range(self.args.runs):
            shutil.rmtree(cache, ignore_errors=True)
            cold.append(self.perf(cfg, 1, {'LINKPY_CACHE_DIR': cache}))
            warm.append(self.perf(cfg, 1, {'LINKPY_CACHE_DIR': cache}))
        shutil.rmtree(cache, ignore_errors=True)
        f = lambda xs, i: statistics.median(x[i] for x in xs)
        return (f(cold, 0), f(warm, 0)) + ((f(cold, 1), f(warm, 1)) if wall else ())


# route -> [(shape, jit test or None, uniqtype test, driver, lib)]
ROUTES = {
    'c-py': [('divide', 'python_bench_divide', 'python_bench_divide_uniqtype', None, None),
             ('structs round', 'python_bench_structs', 'python_bench_structs_uniqtype', None, None)],
    'c-lua': [('divide', 'lua_bench_divide', 'lua_bench_divide_uniqtype', None, None),
              # No JIT twin: the JIT Lua marshallers have no array or const
              # char * members.
              ('structs round', None, 'lua_bench_structs_uniqtype', None, None)],
    'py-lua': [('divide', 'cross_py_calls_lua_divide', 'cross_py_calls_lua_divide_uniqtype', 'py', 'mytest'),
               ('describe(Point)', 'cross_py_calls_lua_point', 'cross_py_calls_lua_point_uniqtype', 'py', 'shapes')],
    'lua-py': [('divide', 'cross_bench_lua_py', 'cross_bench_lua_py_uniqtype', 'lua', 'shapes'),
               ('describe(Point)', 'cross_bench_lua_py', 'cross_bench_lua_py_uniqtype', 'lua', 'shapes')],
}


def loadavg():
    return float(open('/proc/loadavg').read().split()[0])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--build', default='build-uq')
    ap.add_argument('--runs', type=int, default=5)
    ap.add_argument('--calls', type=int, default=100000)
    ap.add_argument('--wall', choices=('auto', 'yes', 'no'), default='auto')
    ap.add_argument('--routes', default=','.join(ROUTES))
    ap.add_argument('--perf', default=PERF)
    ap.add_argument('--only', choices=('per-call', 'startup'))
    args = ap.parse_args()
    tests = load_tests(os.path.abspath(args.build))
    tmp = tempfile.mkdtemp(prefix='uq-measure.')
    try:
        r = Runner(args, tests, tmp)
        la = loadavg()
        wall = args.wall == 'yes' or (args.wall == 'auto' and la <= 2)
        print('load average at start: %s' % open('/proc/loadavg').read().strip())
        if not wall:
            print('\nWall-clock start-up times left out: the 1-minute load average is %.2f, above 2.' % la)
        for route in args.routes.split(','):
            print('\n## %s\n' % route)
            if args.only != 'startup':
                per_call(r, args, route)
            if args.only != 'per-call':
                startup(r, args, route, wall)
            sys.stdout.flush()
        print('\nload average at end: %s' % open('/proc/loadavg').read().strip())
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def per_call(r, args, route):
    print('Instructions:u per call, (count at 2N - count at N) / N, N = %d, median of %d runs '
          '[min-max]; both modes under the liballocs preload.\n' % (args.calls, args.runs))
    print('| shape | JIT | uniqtype | uniqtype / JIT |')
    print('|---|---|---|---|')
    fmt = lambda v: '%.0f [%.0f-%.0f]' % v
    for shape, jit, uq, drv, lib in ROUTES[route]:
        u = r.per_call(r.config(uq, 'uq', drv, shape.split('(')[0], lib))
        j = r.per_call(r.config(jit, 'jit', drv, shape.split('(')[0], lib)) if jit else None
        print('| %s | %s | %s | %s |' % (shape, fmt(j) if j else 'no JIT twin', fmt(u),
                                         '%.2f' % (u[0] / j[0]) if j else '-'))
    if drv := ROUTES[route][0][3]:
        loops = [(shape,) + r.per_call(r.config(ROUTES[route][0][2], 'uq', drv, shape, None))
                 for shape in ('divide', 'describe')]
        print('\nThe host loop alone, a same-VM function in place of the call: '
              + ', '.join('%s %.0f [%.0f-%.0f]' % l for l in loops) + '.')


def startup(r, args, route, wall):
    shape, jit, uq, drv, lib = ROUTES[route][0]
    print('\nStart-up, %s at one call, median of %d runs: instructions:u (millions)%s.\n'
          % (uq.replace('_uniqtype', ''), args.runs, ', wall ms' if wall else ''))
    print('| mode | cold | warm |' + (' cold ms | warm ms |' if wall else ''))
    print('|---|---|---|' + ('---|---|' if wall else ''))
    for mode, test in (('JIT', jit), ('uniqtype', uq)):
        s = r.startup(r.config(test, 'jit' if mode == 'JIT' else 'uq', drv, shape, lib), wall)
        print('| %s | %.1f | %.1f |' % (mode, s[0] / 1e6, s[1] / 1e6)
              + (' %.0f | %.0f |' % s[2:] if wall else ''))


if __name__ == '__main__':
    main()
