#!/usr/bin/env python3
"""stub_compile.py [-B build_dir] [-r rounds] [--tests a,b,...] [--baseline label]
                 [--out dir] [label]

What a linkstub JIT compile costs, and where the time goes. For each test (by
default one per flavour: a Python callee, a Python callee with large structs,
a Lua callee, a Lua host calling Python) the script reads the test's command,
environment and LINKSTUB_BUILD_CMD from `ctest --show-only=json-v1`, and:

1. runs the test with an empty linkstub cache of its own, `-r` times: the
   start of a process that has to compile (`cold_s`), then once more with
   the cache filled (`warm_s`, no compiler);
2. takes the linkstub.cpp the auditor generated from that cache and replays
   the build command on it in a work directory: the whole command
   (`compile_s`), then each translation unit it compiles alone, parsed only
   (`-fsyntax-only`, `<tu>.parse_s`) and compiled to an object
   (`<tu>.object_s`), and the link of those objects with what the command
   links (`link_s`);
3. reads GCC's `-ftime-report` for the generated translation unit (`report`:
   parsing, template instantiation, optimisation and code generation), and
   whether a precompiled header the command names with `-include` was used
   (`pch`: `used`, `rejected` with GCC's reason, or `none`).

Every timed process is pinned to one CPU, chosen as cross_bench.py chooses it
(BENCH_CPU overrides); times are min and median over the rounds, wall clock.
The tests must be built (`cmake --build linker/build`).

Writes <out>/<label>.json (default out: <build>/bench/stub_compile/, label:
current) with every sample, the commands, the compiler, the CPU and the commit,
and prints a table. With --baseline, the table gets the ratio of each time to
the same one in <out>/<baseline>.json, so that two builds (or the same build
before and after a change) are compared run against run:

  stub_compile.py before                       # on the old build
  ... change, rebuild ...
  stub_compile.py --baseline before after      # ratios to the old run
  stub_compile.py -r 1 --tests python_struct   # a quick look
"""
import argparse
import datetime
import json
import os
import re
import shlex
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cross_bench as cb  # noqa: E402  (ctest reading, CPU choice, git, cpu model)

DEFAULT_TESTS = ["python_struct", "python_bench_structs", "lua_struct", "cross_lua_calls_py_point"]
SOURCE_EXT = (".cpp", ".cc", ".cxx", ".c")
OBJECT_EXT = (".o", ".a")
REPORT_ROWS = {
    "phase parsing": "parsing",
    "phase lang. deferred": "deferred",
    "phase opt and generate": "opt_generate",
    "template instantiation": "templates",
    "preprocessing": "preprocessing",
    "TOTAL": "total",
}


# ------------------------------------------------------------ the build command
def split_build_command(command):
    """The parts of a LINKSTUB_BUILD_CMD: {'compiler', 'compile_flags' (what
    every translation unit is compiled with, -include and its file kept
    together), 'sources', 'objects', 'link' (libraries and linker options, in
    order), 'output'}. Raises ValueError on a command this cannot replay (one
    that runs a script or make instead of the compiler)."""
    tokens = shlex.split(command)
    if not tokens:
        raise ValueError("empty build command")
    compiler = tokens[0]
    if os.path.basename(compiler) in ("sh", "bash", "make") or compiler.endswith(".sh"):
        raise ValueError(f"the build command runs {compiler}, not a compiler: cannot replay it")
    parts = {"compiler": compiler, "compile_flags": [], "sources": [], "objects": [],
             "link": [], "output": None}
    i = 1
    while i < len(tokens):
        tok = tokens[i]
        nxt = tokens[i + 1] if i + 1 < len(tokens) else None
        if tok == "-o":
            parts["output"] = nxt
            i += 2
            continue
        if tok in ("-include", "-imacros", "-isystem", "-iquote", "-x"):
            parts["compile_flags"] += [tok, nxt]
            i += 2
            continue
        if tok == "-shared":
            pass
        elif tok.startswith(("-l", "-L", "-Wl,")) or (not tok.startswith("-") and ".so" in os.path.basename(tok)):
            parts["link"].append(tok)
        elif not tok.startswith("-") and tok.endswith(SOURCE_EXT):
            parts["sources"].append(tok)
        elif not tok.startswith("-") and tok.endswith(OBJECT_EXT):
            parts["objects"].append(tok)
        else:
            parts["compile_flags"].append(tok)
        i += 1
    if not parts["sources"]:
        raise ValueError("the build command compiles no source file")
    return parts


def object_name(source):
    """The object a translation unit is compiled to in the work directory."""
    return os.path.basename(source) + ".o"


# ------------------------------------------------------------- GCC's own output
def parse_time_report(text):
    """{key: wall seconds} for the rows of a GCC -ftime-report that
    REPORT_ROWS names. The wall column is the last number before the memory
    column; GCC 13+ prints only wall, older ones usr/sys/wall."""
    found = {}
    for line in text.splitlines():
        name, _, rest = line.partition(":")
        key = REPORT_ROWS.get(name.strip().lstrip("|"))
        if key is None or key in found:
            continue
        nums = re.findall(r"([0-9]+\.[0-9]+)\s*\(", rest)
        if not nums:
            nums = re.findall(r"([0-9]+\.[0-9]+)", rest)
        if nums:
            found[key] = float(nums[-1])
    return found


def parse_pch_status(text, pch_header):
    """'used', 'rejected: <reason>' or 'none', from the stderr of a
    `-H -Winvalid-pch` compile. GCC marks a precompiled header it loads with
    a '!' line and explains one it cannot use in a warning."""
    if pch_header is None:
        return "none"
    for line in text.splitlines():
        if line.startswith("! ") and line.rstrip().endswith(".gch"):
            return "used"
    reasons = [line.split("warning:", 1)[1].strip() for line in text.splitlines()
               if "warning:" in line and ("pch" in line.lower() or ".gch" in line)]
    return "rejected: " + ("; ".join(reasons) if reasons else "no .gch next to " + pch_header)


def pch_header(compile_flags):
    """The file named by -include, or None."""
    for i, tok in enumerate(compile_flags[:-1]):
        if tok == "-include":
            return compile_flags[i + 1]
    return None


# ---------------------------------------------------------------------- timing
def timed(argv, *, cpu, cwd=None, env=None, check=True):
    """Wall seconds of one pinned run of argv (and its stderr)."""
    start = time.perf_counter()
    p = subprocess.run(["taskset", "-c", str(cpu)] + argv, cwd=cwd, env=env,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, errors="replace")
    elapsed = time.perf_counter() - start
    if check and p.returncode != 0:
        raise RuntimeError(f"{shlex.join(argv)} failed ({p.returncode}):\n{p.stderr[-2000:]}")
    return elapsed, p.stderr


def summary(samples):
    return {"min": min(samples), "median": statistics.median(samples), "samples": samples}


def test_env(spec, cache_dir):
    env = {k: v for k, v in os.environ.items() if k not in ("LD_AUDIT", "LD_PRELOAD")}
    env.update(spec.env)
    env["LINKPY_CACHE_DIR"] = cache_dir
    env["LINKPY_BENCH_CALLS"] = "1"
    return env


def measure_test(name, spec, rounds, cpu, scratch):
    """Everything this script reports about one test."""
    cmd = spec.env.get("LINKSTUB_BUILD_CMD")
    if not cmd:
        return {"status": "failed", "note": "the test sets no LINKSTUB_BUILD_CMD"}
    parts = split_build_command(cmd)
    out = {"status": "ok", "build_cmd": cmd, "parts": parts}

    # 1. process starts: cold (compiles) and warm (cache hit)
    cold, cache = [], None
    for r in range(rounds):
        cache = os.path.join(scratch, f"cache-{name}-{r}")
        shutil.rmtree(cache, ignore_errors=True)
        os.makedirs(cache)
        t, err = timed(spec.command, cpu=cpu, cwd=spec.workdir, env=test_env(spec, cache), check=False)
        entries = [e for e in os.listdir(cache) if os.path.isdir(os.path.join(cache, e))]
        if not entries:
            return {"status": "failed", "note": "no linkstub was compiled and cached:\n" + err[-1500:]}
        cold.append(t)
    out["cold_s"] = summary(cold)
    out["warm_s"] = summary([timed(spec.command, cpu=cpu, cwd=spec.workdir,
                                   env=test_env(spec, cache), check=False)[0] for _ in range(rounds)])

    # 2. the build command, replayed on the generated linkstub.cpp
    entry = next(os.path.join(cache, e) for e in sorted(os.listdir(cache))
                 if os.path.isfile(os.path.join(cache, e, "linkstub.cpp")))
    work = os.path.join(scratch, f"work-{name}")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    shutil.copy(os.path.join(entry, "linkstub.cpp"), work)
    with open(os.path.join(work, "linkstub.cpp")) as f:
        out["linkstub_lines"] = sum(1 for _ in f)
    env = test_env(spec, cache)
    cxx, flags = parts["compiler"], parts["compile_flags"]
    out["compile_s"] = summary([timed(["sh", "-c", cmd], cpu=cpu, cwd=work, env=env)[0] for _ in range(rounds)])
    tus = {}
    for src in parts["sources"]:
        tu = os.path.basename(src)
        tus[tu] = {
            "parse_s": summary([timed([cxx, *flags, "-fsyntax-only", src], cpu=cpu, cwd=work, env=env)[0]
                                for _ in range(rounds)]),
            "object_s": summary([timed([cxx, *flags, "-c", src, "-o", object_name(src)], cpu=cpu, cwd=work,
                                       env=env)[0] for _ in range(rounds)]),
        }
    out["tus"] = tus
    link = [cxx, "-shared", "-o", "replay.so", *[object_name(s) for s in parts["sources"]],
            *parts["objects"], *parts["link"]]
    out["link_s"] = summary([timed(link, cpu=cpu, cwd=work, env=env)[0] for _ in range(rounds)])

    # 3. GCC's view of the generated translation unit
    _, report = timed([cxx, *flags, "-c", "linkstub.cpp", "-o", "/dev/null", "-ftime-report"],
                      cpu=cpu, cwd=work, env=env)
    out["report"] = parse_time_report(report)
    hdr = pch_header(flags)
    _, h = timed([cxx, *flags, "-H", "-Winvalid-pch", "-fsyntax-only", "linkstub.cpp"],
                 cpu=cpu, cwd=work, env=env)
    out["pch"] = parse_pch_status(h, hdr)
    return out


# ----------------------------------------------------------------------- output
def table_rows(results, baseline=None):
    """One row per test: the headline times (min over rounds), and with a
    baseline the ratio of each to the baseline's."""
    rows = []
    for name, r in results.items():
        if r.get("status") != "ok":
            rows.append({"test": name, "status": r.get("status", "?"), "note": r.get("note", "")})
            continue
        row = {"test": name, "status": "ok",
               "cold_s": r["cold_s"]["min"], "warm_s": r["warm_s"]["min"],
               "compile_s": r["compile_s"]["min"], "link_s": r["link_s"]["min"],
               "generated_parse_s": r["tus"].get("linkstub.cpp", {}).get("parse_s", {}).get("min"),
               "generated_object_s": r["tus"].get("linkstub.cpp", {}).get("object_s", {}).get("min"),
               "other_tus_object_s": sum(t["object_s"]["min"] for tu, t in r["tus"].items()
                                          if tu != "linkstub.cpp"),
               "pch": r["pch"]}
        for k, v in r["report"].items():
            row["report_" + k] = v
        b = (baseline or {}).get(name)
        if b and b.get("status") == "ok":
            for k in ("cold_s", "compile_s"):
                row[k + "_vs_base"] = row[k] / b[k]["min"]
        rows.append(row)
    return rows


def print_table(rows):
    heads = ["test", "cold_s", "cold_s_vs_base", "warm_s", "compile_s", "compile_s_vs_base",
             "generated_parse_s", "generated_object_s", "other_tus_object_s", "link_s",
             "report_parsing", "report_templates", "report_opt_generate", "pch"]
    heads = [h for h in heads if any(h in r for r in rows)]

    def cell(r, h):
        v = r.get(h, "")
        if isinstance(v, float):
            return f"{v:.2f}x" if h.endswith("_vs_base") else f"{v:.3f}"
        return str(v)
    cells = [[cell(r, h) for h in heads] for r in rows]
    widths = [max(len(h), *(len(c[i]) for c in cells)) for i, h in enumerate(heads)]
    print("  ".join(h.ljust(w) for h, w in zip(heads, widths)))
    for c in cells:
        print("  ".join(x.ljust(w) for x, w in zip(c, widths)))
    for r in rows:
        if r["status"] != "ok":
            print(f"{r['test']}: {r['status']}: {r['note']}")


def compiler_version(cxx):
    try:
        return subprocess.run([cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    except (OSError, IndexError):
        return "unknown"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[1],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("label", nargs="?", default="current")
    ap.add_argument("-B", "--build", default=os.path.join(cb.REPO, "linker", "build"))
    ap.add_argument("-r", "--rounds", type=int, default=3)
    ap.add_argument("--tests", default=",".join(DEFAULT_TESTS))
    ap.add_argument("--baseline", help="label of an earlier run in the same --out directory")
    ap.add_argument("--out")
    args = ap.parse_args(argv)
    if args.rounds < 1:
        ap.error("-r must be at least 1")
    build = os.path.abspath(args.build)
    out_dir = os.path.abspath(args.out or os.path.join(build, "bench", "stub_compile"))
    os.makedirs(out_dir, exist_ok=True)

    doc = json.loads(subprocess.run(["ctest", "--show-only=json-v1"], cwd=build, check=True,
                                    capture_output=True, text=True).stdout)
    allowed = os.sched_getaffinity(0)
    cpu = int(os.environ["BENCH_CPU"]) if os.environ.get("BENCH_CPU") else \
        cb.pick_cpu(allowed, *cb._read_topology(allowed))
    baseline = None
    if args.baseline:
        with open(os.path.join(out_dir, args.baseline + ".json")) as f:
            baseline = json.load(f)["results"]

    results = {}
    with tempfile.TemporaryDirectory(prefix="stub_compile-", dir=out_dir) as scratch:
        for name in args.tests.split(","):
            spec = cb.spec_from_ctest_json(doc, name)
            if spec is None:
                results[name] = {"status": "missing", "note": f"no test {name} in {build}"}
                continue
            print(f"stub_compile: {name} ...", file=sys.stderr, flush=True)
            try:
                results[name] = measure_test(name, spec, args.rounds, cpu, scratch)
            except (RuntimeError, ValueError) as e:
                results[name] = {"status": "failed", "note": str(e)}

    first = next((r for r in results.values() if r.get("status") == "ok"), None)
    record = {
        "label": args.label,
        "date": datetime.datetime.now().isoformat(timespec="seconds"),
        "build": build, "rounds": args.rounds, "cpu": cpu, "cpu_model": cb._cpu_model(),
        "compiler": compiler_version(first["parts"]["compiler"]) if first else None,
        "git": cb._git(cb.REPO), "loadavg": os.getloadavg(),
        "results": results,
    }
    path = os.path.join(out_dir, args.label + ".json")
    with open(path, "w") as f:
        json.dump(record, f, indent=1)
    print_table(table_rows(results, baseline))
    print(f"\n(seconds, min of {args.rounds}, CPU {cpu}; written to {path})")
    return 0 if all(r.get("status") == "ok" for r in results.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
