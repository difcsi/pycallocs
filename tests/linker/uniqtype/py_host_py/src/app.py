"""A Python host loading a uniqtype-mode Python stub library: _linkpy_uq
refuses it, as the auditor refuses a same-language linkstub. The test passes
on the refusal's text."""
import linkpy

m = linkpy.load("mytest")
raise SystemExit(f"unexpectedly loaded a Python callee into a Python host: twice(2) = {m.twice(2)}")
