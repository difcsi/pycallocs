# tests/linker/bench/test_stub_compile.py
import os, sys, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stub_compile as sc

CMD = ("/usr/bin/g++-16 -std=c++26 -freflection -O2 -g -fPIC -Winvalid-pch "
       "-include /b/linkstub/py/linkstub_pch.hpp -shared -o liblinkstub.so linkstub.cpp "
       "/b/linkstub/pycpputils.cpp.o -I/r/common -I/usr/include/python3.14 "
       "/usr/lib/python3.14/config-3.14-x86_64-linux-gnu/libpython3.14.so -ldl -lm")

OLD_CMD = ("/usr/bin/g++-16 -std=c++26 -freflection -O2 -g -shared -fPIC -o liblinkstub.so linkstub.cpp "
           "/r/lua/luacpputils.cpp -I/r/lua -I/usr/include/lua5.5 -L/usr/lib/x86_64-linux-gnu -llua5.5")

# GCC 16's -ftime-report, abridged.
REPORT = """
Time variable                                  wall           GGC
 phase setup                        :   0.00 (  0%)  1865k (  1%)
 phase parsing                      :   0.51 ( 51%)   159M ( 69%)
 phase lang. deferred               :   0.39 ( 38%)    57M ( 25%)
 phase opt and generate             :   0.10 ( 10%)    10M (  5%)
 |name lookup                       :   0.05 (  5%)  4951k (  2%)
 preprocessing                      :   0.07 (  7%)    14M (  6%)
 template instantiation             :   0.39 ( 39%)    63M ( 28%)
 TOTAL                              :   1.01          230M
"""


class SplitCommand(unittest.TestCase):
    def test_prebuilt(self):
        p = sc.split_build_command(CMD)
        self.assertEqual(p["compiler"], "/usr/bin/g++-16")
        self.assertEqual(p["sources"], ["linkstub.cpp"])
        self.assertEqual(p["objects"], ["/b/linkstub/pycpputils.cpp.o"])
        self.assertEqual(p["output"], "liblinkstub.so")
        self.assertIn("-include", p["compile_flags"])
        self.assertEqual(p["compile_flags"][p["compile_flags"].index("-include") + 1],
                         "/b/linkstub/py/linkstub_pch.hpp")
        self.assertNotIn("-shared", p["compile_flags"])
        self.assertEqual(p["link"][0], "/usr/lib/python3.14/config-3.14-x86_64-linux-gnu/libpython3.14.so")
        self.assertEqual(p["link"][1:], ["-ldl", "-lm"])
        self.assertEqual(sc.pch_header(p["compile_flags"]), "/b/linkstub/py/linkstub_pch.hpp")

    def test_sources(self):
        p = sc.split_build_command(OLD_CMD)
        self.assertEqual(p["sources"], ["linkstub.cpp", "/r/lua/luacpputils.cpp"])
        self.assertEqual(p["objects"], [])
        self.assertEqual(p["link"], ["-L/usr/lib/x86_64-linux-gnu", "-llua5.5"])
        self.assertIsNone(sc.pch_header(p["compile_flags"]))

    def test_wrapper_refused(self):
        with self.assertRaises(ValueError):
            sc.split_build_command("sh logged_build.sh g++ a.cpp")
        with self.assertRaises(ValueError):
            sc.split_build_command("make liblinkstub")


class GccOutput(unittest.TestCase):
    def test_time_report(self):
        r = sc.parse_time_report(REPORT)
        self.assertEqual(r, {"parsing": 0.51, "deferred": 0.39, "opt_generate": 0.10,
                             "preprocessing": 0.07, "templates": 0.39, "total": 1.01})

    def test_pch_used(self):
        h = ". /usr/include/c++/16/mutex\n! /b/linkstub/py/linkstub_pch.hpp.gch\n"
        self.assertEqual(sc.parse_pch_status(h, "/b/linkstub/py/linkstub_pch.hpp"), "used")

    def test_pch_rejected(self):
        h = ("x: warning: /b/py/linkstub_pch.hpp.gch: not used because `DEBUG' not defined [-Winvalid-pch]\n"
             ". /b/py/linkstub_pch.hpp\n")
        s = sc.parse_pch_status(h, "/b/py/linkstub_pch.hpp")
        self.assertTrue(s.startswith("rejected: "), s)
        self.assertIn("DEBUG", s)

    def test_pch_none(self):
        self.assertEqual(sc.parse_pch_status("", None), "none")


class Table(unittest.TestCase):
    def result(self, cold, compile_):
        s = lambda v: {"min": v, "median": v, "samples": [v]}
        return {"status": "ok", "cold_s": s(cold), "warm_s": s(0.1), "compile_s": s(compile_),
                "link_s": s(0.04), "tus": {"linkstub.cpp": {"parse_s": s(0.3), "object_s": s(0.5)},
                                          "pycpputils.cpp": {"parse_s": s(0.8), "object_s": s(1.0)}},
                "report": {"parsing": 0.2}, "pch": "used"}

    def test_ratio_to_baseline(self):
        rows = sc.table_rows({"t": self.result(1.0, 0.5)}, {"t": self.result(2.0, 2.0)})
        self.assertAlmostEqual(rows[0]["cold_s_vs_base"], 0.5)
        self.assertAlmostEqual(rows[0]["compile_s_vs_base"], 0.25)
        self.assertAlmostEqual(rows[0]["other_tus_object_s"], 1.0)

    def test_failed_row(self):
        rows = sc.table_rows({"t": {"status": "missing", "note": "no test t"}})
        self.assertEqual(rows[0]["status"], "missing")


if __name__ == "__main__":
    unittest.main()
