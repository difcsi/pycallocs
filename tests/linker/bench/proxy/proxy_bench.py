#!/usr/bin/env python3
"""proxy_bench.py [-B build] [-r reps] [--cpu N] [--label L] [--calls N]
                 [--preload SO] [--route-build DIR] [--only REGEX]
proxy_bench.py [-B build] --compare A B

What a proxy's life costs, in user-mode CPU cycles counted inside the measured
process (perf_event_open around the timed loop, pcount.c), so start-up, the
JIT compile of a linkstub and the clock swings of a shared machine stay out of
the numbers. Every item also reports user instructions and how many liballocs
heap-case queries (`__liballocs_hit_heap_case`) one iteration makes.

Items (README.md, "Proxy life cycle"):
  pfa_fresh pfa_cycle1000 pfa_hit pfa_hit1000 describe_proxy describe_ns
                   micro_py.py: allocs.proxy_from_address on a C-owned point
  route_value route_ref route_native
                   app_counted.lua: the Lua -> Python describe loop of the bench
                   routes (by value, by reference, contrib/lua native view)
  c_full c_noop    micro_lua.lua: the C side of the host wrapper, ptr_from_proxy
  walk_raw_fresh walk_raw_kept walk_alaska_fresh walk_alaska_kept
                   walk_py.py / walk_elflib.py: per node visit of a tree walk
                   whose proxies die after the visit (fresh) or are kept
  q_empty q_alloc_info q_alloc_info_sized q_attach_detach q_getenv
                   qcost.py: one liballocs query, from C

-r is the number of repetitions: inside the tool for the micro-benchmarks and
the route loops, whole processes for the walks. An item's `cycles` is the
median over them, `cycles_min` the minimum. Everything runs pinned to one CPU
(the choice of cross_bench.py; BENCH_CPU or --cpu override). Results go to
<build>/bench/proxy/<label>.json; --compare A B prints one line per item.

Paths come from the build: the ctest listing (environments, working
directories), CMakeCache.txt (PYTHON, LINKPY_ALLOCS_PYTHONPATH) and the tools
built by `cmake --build <build> --target bench_proxy_tools`. --preload SO
replaces the liballocs_preload.so entry of every LD_PRELOAD used (for a
liballocs other than the one the build was configured with); --route-build
takes the route items (ctest environments) from another build."""
import argparse
import datetime
import json
import os
import re
import statistics
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
from cross_bench import _read_topology, cmake_cache_values, pick_cpu, spec_from_ctest_json  # noqa: E402

MICRO_PY = ["pfa_fresh", "pfa_cycle1000", "pfa_hit", "pfa_hit1000", "describe_proxy", "describe_ns"]
ROUTES = [("route_value", "cross_bench_lua_py", "value"),
          ("route_ref", "cross_bench_lua_py_ref", "ref"),
          ("route_native", "cross_bench_lua_py_native", "ref")]
MICRO_LUA = ["c_full", "c_noop"]
WALKS = [("walk_raw_fresh", "raw", "fresh"), ("walk_raw_kept", "raw", "kept"),
         ("walk_alaska_fresh", "alaska", "fresh"), ("walk_alaska_kept", "alaska", "kept")]
QCOST = ["q_empty", "q_alloc_info", "q_alloc_info_sized", "q_attach_detach", "q_getenv"]
ITEMS = MICRO_PY + [r[0] for r in ROUTES] + MICRO_LUA + [w[0] for w in WALKS] + QCOST
MICRO_N, WALK_NODES, WALK_PASSES, TIMEOUT = 300000, 1023, 50, 900


class Failed(Exception):
    pass


def stat(rows, key):
    return statistics.median(r[key] for r in rows)


def summarize(rows):
    """rows: dicts with cycles, instr, queries (queries None when not counted)."""
    qs = [r["queries"] for r in rows if r["queries"] is not None and r["queries"] >= 0]
    return {"cycles": stat(rows, "cycles"), "cycles_min": min(r["cycles"] for r in rows),
            "instr": stat(rows, "instr"), "queries": statistics.median(qs) if qs else None,
            "samples": len(rows)}


class Bench:
    def __init__(self, a):
        self.a = a
        self.build = os.path.abspath(a.build)
        self.route_build = os.path.abspath(a.route_build or a.build)
        self.pb = os.path.join(self.build, "bench", "proxy")
        cache = open(os.path.join(self.build, "CMakeCache.txt")).read()
        v = cmake_cache_values(cache, ["PYTHON", "LINKPY_ALLOCS_PYTHONPATH"])
        self.python = v["PYTHON"] or sys.executable
        self.pypath = v["LINKPY_ALLOCS_PYTHONPATH"] or os.path.join(self.build, "python")
        self.specs = {}
        for b in {self.build, self.route_build}:
            doc = json.loads(subprocess.run(["ctest", "--test-dir", b, "--show-only=json-v1"],
                                            capture_output=True, text=True, check=True).stdout)
            self.specs[b] = doc
        allowed = os.sched_getaffinity(0)
        if a.cpu is not None:
            self.cpu, self.cpu_choice = a.cpu, "--cpu"
        elif os.environ.get("BENCH_CPU", "").isdigit():
            self.cpu, self.cpu_choice = int(os.environ["BENCH_CPU"]), "BENCH_CPU"
        else:
            self.cpu, self.cpu_choice = pick_cpu(allowed, *_read_topology(allowed)), "chosen automatically"
        if self.cpu not in allowed:
            raise SystemExit(f"proxy_bench: cpu {self.cpu} is not one this process may run on")

    # ------------------------------------------------------------- environment
    def spec(self, name, build=None):
        s = spec_from_ctest_json(self.specs[build or self.route_build], name)
        if s is None:
            raise Failed(f"no ctest {name} in {build or self.route_build}")
        return s

    def env(self, spec, audit=False, **extra):
        """The caller's environment without loader variables, then the test's
        (minus its auditor unless `audit`), with --preload applied."""
        env = {k: v for k, v in os.environ.items() if k not in ("LD_AUDIT", "LD_PRELOAD", "PYTHONPATH")}
        env.update(spec.env)
        if not audit:
            env.pop("LD_AUDIT", None)
        if self.a.preload and env.get("LD_PRELOAD"):
            env["LD_PRELOAD"] = ":".join(self.a.preload if os.path.basename(p) == "liballocs_preload.so" else p
                                         for p in env["LD_PRELOAD"].split(":"))
        env["PROXY_BENCH_LIB"] = self.pb
        env.update(extra)
        return env

    def lua_cpath(self, env):
        return self.pb + "/?.so;" + env.get("LUA_CPATH", ";")

    def run(self, cmd, env, cwd):
        p = subprocess.run(["taskset", "-c", str(self.cpu)] + cmd, env=env, cwd=cwd, capture_output=True,
                           text=True, errors="replace", timeout=TIMEOUT)
        out = p.stdout + "\n" + p.stderr
        if p.returncode != 0:
            tail = [l for l in out.splitlines() if l.strip()][-3:]
            raise Failed(f"exit {p.returncode}: " + " | ".join(tail))
        return out

    # --------------------------------------------------------------- measuring
    def micro_py(self, op):
        spec = self.spec("cross_bench_lua_py_ref")
        env = self.env(spec, PYTHONPATH=self.pypath, SHAPES_DIR=self.shapes_dir())
        out = self.run([self.python, os.path.join(HERE, "micro_py.py"), op, str(MICRO_N), str(self.a.r)],
                       env, spec.workdir)
        m = re.search(rf"^micro {op}: .* instr (\d+) cycles (\d+) \(min (\d+)\) queries ([0-9.]+)", out, re.M)
        if not m:
            raise Failed("no result line")
        return {"cycles": float(m[2]), "cycles_min": float(m[3]), "instr": float(m[1]),
                "queries": float(m[4]), "samples": self.a.r}

    def shapes_dir(self):
        spec = self.spec("cross_bench_lua_py_ref")
        app = next((c for c in spec.command if c.endswith("app.lua")), None)
        if not app:
            raise Failed("cannot locate the route's source directory")
        return os.path.join(os.path.dirname(app))

    def route(self, test, mode):
        spec = self.spec(test)
        env = self.env(spec, audit=True, APPMODE=mode, LINKPY_BENCH_CALLS=str(self.a.calls),
                       LINKPY_BENCH_REPS=str(self.a.r))
        if "LINKPY_CROSS_BYREF" in env:
            env["PYTHONPATH"] = self.pypath
        env["LUA_CPATH"] = self.lua_cpath(env)
        out = self.run(spec.command[:-1] + [os.path.join(HERE, "app_counted.lua")], env, spec.workdir)
        want = {"cross_bench_lua_py_ref": "proxy", "cross_bench_lua_py_native": "native"}.get(test)
        if want and f"info view={want}" not in out:
            raise Failed(f"the route did not run the {want} view")
        rows = [{"instr": float(m[1]), "cycles": float(m[2]), "queries": float(m[3])}
                for m in re.finditer(r"counted describe: instr (-?[0-9.]+) cycles (-?[0-9.]+) us \S+ queries (-?[0-9.]+)", out)]
        if not rows:
            raise Failed("no result line")
        return summarize(rows)

    def micro_lua(self, op):
        spec = self.spec("cross_bench_lua_py_ref")
        env = self.env(spec)
        env["LUA_CPATH"] = self.lua_cpath(env)
        out = self.run([spec.command[0], os.path.join(HERE, "micro_lua.lua"), op, str(MICRO_N), str(self.a.r)],
                       env, spec.workdir)
        m = re.search(rf"^micro {op}: .* instr (\d+) cycles (\d+) \(min (\d+)\) queries (-?[0-9.]+)", out, re.M)
        if not m:
            raise Failed("no result line")
        return {"cycles": float(m[2]), "cycles_min": float(m[3]), "instr": float(m[1]),
                "queries": float(m[4]) if float(m[4]) >= 0 else None, "samples": self.a.r}

    def walk(self, kind, mode):
        if kind == "raw":
            spec = self.spec("cross_bench_lua_py_ref")
            if not os.path.exists(os.path.join(self.pb, "bintree.so")):
                raise Failed("bintree.so is not built (target bench_proxy_tools)")
            env = self.env(spec, PYTHONPATH=self.pypath, META_BASE=os.path.join(self.pb, "meta"))
            cmd = [self.python, os.path.join(HERE, "walk_py.py"), os.path.join(self.pb, "bintree.so"),
                   str(WALK_NODES), str(WALK_PASSES), mode]
            cwd = spec.workdir
        else:
            # The Alaska bintree of tests/py, in that suite's environment (its
            # auditor included); elflib searches ./ first, so cwd is a test's directory.
            spec = self.spec("struct_self_ptr", self.build)
            test = next((c[len("-DTESTPY="):] for c in self.test_command("struct_self_ptr") if c.startswith("-DTESTPY=")), None)
            if not test:
                raise Failed("cannot locate the test's directory")
            env = self.env(spec, audit=True)
            cmd = [self.python, os.path.join(HERE, "walk_elflib.py"), str(WALK_NODES), str(WALK_PASSES), mode]
            cwd = os.path.dirname(test)
        rows = []
        for _ in range(self.a.r):
            out = self.run(cmd, env, cwd)
            m = re.search(r"per node visit instr (\d+) cycles (\d+) ns \S+ heap_queries ([0-9.]+)", out)
            if not m:
                raise Failed("no result line")
            rows.append({"instr": float(m[1]), "cycles": float(m[2]), "queries": float(m[3])})
        return summarize(rows)

    def test_command(self, name):
        for t in self.specs[self.build].get("tests", []):
            if t.get("name") == name:
                return t.get("command") or []
        return []

    def qcost(self):
        spec = self.spec("cross_bench_lua_py_ref")
        env = self.env(spec, PYTHONPATH=self.pypath)
        out = self.run([self.python, os.path.join(HERE, "qcost.py")], env, spec.workdir)
        res = {}
        for m in re.finditer(r"^qcost (\w+): instr (\d+) cycles (\d+) queries ([0-9.]+)", out, re.M):
            res[m[1]] = {"cycles": float(m[3]), "cycles_min": float(m[3]), "instr": float(m[2]),
                         "queries": float(m[4]), "samples": 7}
        return res

    # --------------------------------------------------------------------- run
    def measure(self, only):
        items, notes = {}, {}

        def take(name, fn):
            if only and not re.search(only, name):
                return
            try:
                items[name] = fn()
            except Failed as e:
                notes[name] = str(e)
            except (subprocess.TimeoutExpired, OSError) as e:
                notes[name] = f"{type(e).__name__}: {e}"
            print(f"  {name}: " + (f"{items[name]['cycles']:.0f} cycles" if name in items else "FAILED " + notes[name]),
                  file=sys.stderr, flush=True)

        for op in MICRO_PY:
            take(op, lambda op=op: self.micro_py(op))
        for name, test, mode in ROUTES:
            take(name, lambda t=test, m=mode: self.route(t, m))
        for op in MICRO_LUA:
            take(op, lambda op=op: self.micro_lua(op))
        for name, kind, mode in WALKS:
            take(name, lambda k=kind, m=mode: self.walk(k, m))
        if not only or any(re.search(only, q) for q in QCOST):
            try:
                res = self.qcost()
                items.update({k: v for k, v in res.items() if not only or re.search(only, k)})
                print(f"  qcost: {len(res)} items", file=sys.stderr, flush=True)
            except (Failed, subprocess.TimeoutExpired, OSError) as e:
                for q in QCOST:
                    notes[q] = str(e)
                print(f"  qcost: FAILED {e}", file=sys.stderr, flush=True)
        return items, notes


def git_head(path):
    try:
        return subprocess.run(["git", "-C", path, "rev-parse", "--short", "HEAD"], capture_output=True,
                              text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def table(doc):
    lines = [f"label {doc['label']}  commit {doc.get('commit')}  cpu {doc['cpu']} ({doc['cpu_choice']})  "
             f"reps {doc['reps']}  route items from {doc['route_build']}",
             f"{'item':22} {'cycles':>9} {'min':>9} {'instr':>9} {'queries':>8}"]
    for name in ITEMS:
        it = doc["items"].get(name)
        if it:
            q = "-" if it["queries"] is None else f"{it['queries']:.2f}"
            lines.append(f"{name:22} {it['cycles']:9.0f} {it['cycles_min']:9.0f} {it['instr']:9.0f} {q:>8}")
        elif name in doc["notes"]:
            lines.append(f"{name:22} {'not measured: ' + doc['notes'][name]}")
    return "\n".join(lines)


def compare(a, b, build):
    docs = [json.load(open(os.path.join(build, "bench", "proxy", f"{x}.json"))) for x in (a, b)]
    for name in ITEMS:
        x, y = (d["items"].get(name) for d in docs)
        if x and y:
            delta = (y["cycles"] - x["cycles"]) / x["cycles"] * 100 if x["cycles"] else 0.0
            line = f"{name}: {x['cycles']:.0f} -> {y['cycles']:.0f} cycles ({delta:+.1f} %)"
            if x["queries"] != y["queries"]:
                fmt = lambda q: "-" if q is None else f"{q:.2f}"
                line += f", queries {fmt(x['queries'])} -> {fmt(y['queries'])}"
            print(line)
        elif x or y:
            print(f"{name}: only in {a if x else b}")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("-B", "--build", default="build")
    ap.add_argument("-r", type=int, default=5, help="repetitions (default 5)")
    ap.add_argument("--cpu", type=int)
    ap.add_argument("--label", default="latest")
    ap.add_argument("--calls", type=int, default=200000, help="calls per route loop")
    ap.add_argument("--preload", help="liballocs_preload.so to use in place of the build's")
    ap.add_argument("--route-build", help="build whose ctest environments the route items use")
    ap.add_argument("--only", help="regex: measure only the items it matches")
    ap.add_argument("--compare", nargs=2, metavar=("A", "B"))
    a = ap.parse_args(argv)
    if a.compare:
        compare(*a.compare, os.path.abspath(a.build))
        return 0
    if a.r < 1:
        ap.error("-r must be positive")
    if a.preload:
        a.preload = os.path.abspath(a.preload)
    b = Bench(a)
    print(f"proxy_bench: cpu {b.cpu} ({b.cpu_choice}), {a.r} reps", file=sys.stderr)
    items, notes = b.measure(a.only)
    doc = {"label": a.label, "date": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
           "commit": git_head(HERE), "build": b.build, "route_build": b.route_build, "python": b.python,
           "preload": a.preload, "cpu": b.cpu, "cpu_choice": b.cpu_choice, "reps": a.r, "calls": a.calls,
           "items": items, "notes": notes}
    path = os.path.join(b.pb, a.label + ".json")
    with open(path, "w") as f:
        json.dump(doc, f, indent=1)
    print(table(doc))
    print(f"written: {path}", file=sys.stderr)
    return 1 if any(not v.startswith("no ctest") for v in notes.values()) else 0


if __name__ == "__main__":
    sys.exit(main())
