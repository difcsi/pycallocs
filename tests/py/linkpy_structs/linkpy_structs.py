import collections, ctypes, gc, operator, os, sys
import allocs

obj, integer, long_, chars = ctypes.py_object, ctypes.c_int, ctypes.c_long, ctypes.c_char_p
capsule = ctypes.pythonapi.PyCapsule_GetPointer
capsule.restype, capsule.argtypes = ctypes.c_void_p, [obj, chars]
class Proxies(ctypes.Structure):
    _fields_ = [("version", integer), ("begin", ctypes.PYFUNCTYPE(obj)), ("end", ctypes.PYFUNCTYPE(integer, obj)), ("lend", ctypes.c_void_p),
                ("lend_data", ctypes.PYFUNCTYPE(obj, chars, ctypes.c_size_t, integer, integer, obj))]
m = ctypes.PyDLL(os.path.join(os.environ["PYCALLOCS_TEST_LIBS"], "linkpy_structs", "linkpy_structs.so"))
address = capsule(allocs._linkpy, b"allocs._linkpy")
m.setup(ctypes.c_void_p(address))
api = ctypes.cast(address, ctypes.POINTER(Proxies)).contents
for name in ("lend_dict", "lend_long_dict", "lend_all", "lend_const", "lend_loose", "lend_const_dict", "lend_ring"):
    getattr(m, name).restype, getattr(m, name).argtypes = obj, [obj]
m.add_text.argtypes, m.add_number.argtypes, m.add_object.argtypes = [chars, chars], [chars, long_], [chars, obj]
m.point_to.argtypes = [ctypes.c_size_t, chars]
m.set_number.argtypes, m.entry_kind.argtypes, m.entry_kind.restype = [ctypes.c_size_t, long_], [ctypes.c_size_t], long_

def outcome(f, *args):
    try: r = f(*args)
    except Exception as e: return type(e).__name__, str(e)
    return r
def refused(f, *args): print(*outcome(f, *args))
def check(*results):
    for i, r in enumerate(results):
        if r is not True: print("wrong:", i, r)
    print(len(results), "checked")

call = api.begin()
thing = ["Python's"]
def build():
    m.restart()
    m.add_text(b"PATH", b"/hello"); m.add_number(b"n", 5); m.add_object(b"obj", thing)
    m.add_text(b"twice", b"first"); m.add_text(b"QUERY", b""); m.add_text(b"twice", b"last"); m.add_text(b"caf\xe9", b"\xe9")
    return m.lend_dict(call)
expected = {"PATH": "/hello", "n": 5, "obj": thing, "twice": "last", "QUERY": "", "caf\xe9": "\xe9"}

print("== dict, read")
d = build()
check(d["PATH"] == "/hello", type(d["PATH"]) is not str, isinstance(d["PATH"], str), d["n"] == 5, d["obj"] is thing, d["obj"] is d["obj"],
      d["twice"] == "last", d["caf\xe9"] == "\xe9", d[d["PATH"].__class__("PATH")] == "/hello", len(d) == 6, bool(d), "PATH" in d, "path" not in d, 3 not in d,
      "đ" not in d, d.get("PATH") == "/hello", d.get("nope") is None, d.get("nope", 4) == 4, isinstance(d, dict), type(d) is not dict,
      isinstance(d, allocs.Proxy), d.__class__ is dict)
m.set_number(1, 6)
seen = d["n"] == 6 and d.get("n") == 6
d["new"] = 1; items = d.items(); m.set_number(1, 7); m.point_to(0, b"/other")
check(seen, d["n"] == 7, ("n", 7) in items, dict(items)["n"] == 7, "'n': 7" in repr(d), d["PATH"] == "/other", "new" in d, m.lend_dict(call) is d)
m.point_to(0, b"/hello")
m.set_number(1, 5)
check(d["n"] == 5 and m.value_flags() == 0, m.lend_const_dict(call)["n"] == 5 and m.value_flags() == 2)
names = list(build())
check(all(isinstance(n, str) and type(n) is not str for n in names), d[names[0]] == "/hello", names == list(expected))
d = build()
refused(lambda: d["nope"])
refused(lambda: d[["unhashable"]])
refused(lambda: ["unhashable"] in d)
refused(lambda: hash(d))
refused(lambda: ",".join(d))
refused(lambda: d.nope)
class Index:
    def __init__(s, n): s.n = n
    def __index__(s): gc.collect(); return s.n
refused(lambda: m.lend_long_dict(call))
m.restart()
check(len(m.lend_dict(call)) == 0, not m.lend_dict(call), m.lend_dict(call) == {})

def utf8(text, data=[]):
    data.append(text.encode())
    return api.lend_data(data[-1], len(data[-1]), 6, 0, call)
d = build()
m.add_number(b"\xc3\xb1", 1)
d = m.lend_dict(call)
check(d[utf8("caf\xe9")] == "\xe9", d[utf8("PATH")] == "/hello", utf8("\xf1") not in d, d[utf8("\xc3\xb1")] == 1, utf8("\u0151") not in d)

print("== dict, as a dict")
def changed(d, f): f(d); return d
def iterate_and(change):
    def f(d):
        for k in d: change(d)
    return f
def seen_later(d):
    keys, items = d.keys(), d.items(); d["new"] = 1; del d["PATH"]
    return list(keys), list(items)
operations = dict(
    keys=lambda d: list(d.keys()), values=lambda d: list(d.values()), items=lambda d: list(d.items()), iter=lambda d: list(iter(d)), reversed=lambda d: list(reversed(d)),
    keys_and=lambda d: sorted(d.keys() & {"n", "x"}), items_in=lambda d: ("n", 5) in d.items(), repr=repr, str=str, dict=dict, unpack=lambda d: {**d, "a": 1}, copy=lambda d: d.copy(),
    set_old=lambda d: changed(d, lambda d: d.__setitem__("PATH", 1)), set_new=lambda d: changed(d, lambda d: d.__setitem__("new", 1)),
    delete=lambda d: changed(d, lambda d: d.__delitem__("twice")), delete_and_add=lambda d: changed(d, lambda d: (d.__delitem__("PATH"), d.__setitem__("PATH", 2))),
    delete_missing=lambda d: d.__delitem__("nope"), pop=lambda d: (d.pop("PATH"), d), pop_missing=lambda d: d.pop("nope"), pop_default=lambda d: d.pop("nope", 3),
    popitem=lambda d: (d.popitem(), d), setdefault_old=lambda d: (d.setdefault("PATH", 1), d), setdefault_new=lambda d: (d.setdefault("new", 1), d),
    update=lambda d: changed(d, lambda d: d.update({"PATH": 1, "z": 2}, y=3)), clear=lambda d: changed(d, lambda d: d.clear()),
    or_=lambda d: d | {"PATH": 1, "z": 2}, ror=lambda d: {"PATH": 1, "z": 2} | d, ior=lambda d: operator.ior(d, {"PATH": 1, "z": 2}), into=lambda d: operator.ior({"PATH": 1}, d),
    or_wrong=lambda d: d | 3, eq=lambda d: d == expected, ne=lambda d: d != expected, eq_other=lambda d: d == {"PATH": 1}, eq_wrong=lambda d: d == 3, less=lambda d: d < {},
    unhashable=lambda d: d.__setitem__([], 1), add_in_loop=iterate_and(lambda d: d.__setitem__(len(d), 1)), delete_in_loop=iterate_and(lambda d: d.popitem()), views=seen_later,
    sorted=lambda d: sorted(d), len=len, get_after_change=lambda d: changed(d, lambda d: d.__setitem__("PATH", None)).get("PATH", 1), match=lambda d: [v for k, v in d.items() if k == "n"],
    pop_new=lambda d: (d.update(a=1), d.pop("a"), d), replace_then_delete=lambda d: changed(d, lambda d: (d.__setitem__("n", 1), d.__delitem__("n"))), add_twice=lambda d: changed(d, lambda d: (d.update(a=1, b=2), d.__delitem__("a"), d.update(a=3))),
    popitem_all=lambda d: [d.popitem() for _ in range(6)] + [d], popitem_empty=lambda d: (d.clear(), d.popitem()), clear_and_add=lambda d: changed(d, lambda d: (d.clear(), d.update(PATH=1))), update_wrong=lambda d: d.update(3), update_pairs=lambda d: changed(d, lambda d: d.update([("n", 1), ("q", 2)])),
    len_after=lambda d: (d.update(a=1, n=2), d.__delitem__("obj"), len(d)), values_in=lambda d: 5 in d.values(), items_and=lambda d: sorted(d.items() & {("n", 5), ("x", 1)}), keys_len=lambda d: len(d.keys()), replace_in_loop=lambda d: [d.__setitem__(k, 1) for k in d] and d,
    get_args=lambda d: d.get(), pop_args=lambda d: d.pop(), or_self=lambda d: d | d, fromkeys=lambda d: d.fromkeys("ab"), ne_self=lambda d: d != d, bool_after=lambda d: (d.clear(), bool(d)), reversed_after=lambda d: (d.update(a=1), list(reversed(d))),
    chain=lambda d: dict(collections.ChainMap({}, d)), instance=lambda d: isinstance(d, collections.abc.Mapping))
wrong = 0
for name, f in operations.items():
    theirs, ours = outcome(f, dict(expected)), outcome(f, build())
    if name == "or_wrong" or name == "less": theirs, ours = theirs[0], ours[0]
    if theirs != ours or repr(theirs) != repr(ours):
        wrong += 1; print("wrong:", name, repr(ours), "not", repr(theirs))
print(len(operations), "operations,", wrong, "wrong")
d = build(); d["PATH"] = 1; d["mine"] = d; del d["obj"]
check(m.entry_kind(0) == 1, m.entry_kind(2) == 3, build() == expected, type(build().copy()) is dict, build() == build(), d["mine"] is d, "mine': {...}" in repr(d))

print("== members and lists")
s = m.lend_all(call)
check(s.number == 7, s["number"] == 7, s.real == 2.5, s.name == "a name", s["name"] == "a name", isinstance(s.name, str), s.inner.a == -3, s["inner"]["data"] == "inner",
      s.next.number == 8, s.next.next.number == 7, s.next.next.next.next.name == "a name", s.next.lines == [], len(s.next.ints) == 0, s.next.name == "", isinstance(s, allocs.Proxy))
s.number = Index(70); s["real"] = 0.5; s.inner.a = 9
check(m.number() == 70, s.real == 0.5, s.inner["a"] == 9)
c = m.lend_const(call)
check(c.number == 3, c.inner.a == 4)
refused(lambda: setattr(c, "number", 1))
refused(lambda: setattr(c.inner, "a", 1))
m.set_all_number(71)
check(s.number == 71)
l, n = s.lines, s.ints
check(len(l) == 3, l[0] == "one", l[-1] == "six", l[1:] == ["two", "six"], type(l[1:]) is list, list(l) == ["one", "two", "six"], "two" in l, "xx" not in l, [x for x in l][2] == "six",
      l == ["one", "two", "six"], l != ["one"], list(reversed(l)) == ["six", "two", "one"], ",".join(map(str, l)) == "one,two,six", list(n) == [0, 10, 20, 30], 20 in n, bool(l))
n[1] = 11
check(m.int_at(1) == 11, n[1] == 11)
check(s.counts[5] == 50, s.counts == {5: 50, 6: 60}, 7 not in s.counts, len(s.counts) == 2, s.counts.get(6) == 60)
o = m.lend_loose(call)
o["items"][1].count = 7
check(o.id == 1, len(o["items"]) == 2, [i.id for i in o["items"]] == [0, 1], m.loose_count(1) == 7, "items: [(shape_count){id: 0" in repr(o))
check((o.byte, o.tiny) == (200, -3), type(o["byte"]) is int)
o.byte, o.tiny = 255, -128
check((o.byte, o.tiny) == (255, -128))
for f in (lambda: setattr(o, "byte", 256), lambda: setattr(o, "byte", -1), lambda: setattr(o, "tiny", 128), lambda: setattr(o, "byte", 2**70)): refused(f)
s.counts["mine"] = 1
check(s.inner is s.inner, s.next.next is s, s.lines is s.lines, s.counts["mine"] == 1, s.inner is not s.next.inner, o["items"][0] is o["items"][0])
del s.counts["mine"]
print(s)
for f in (lambda: l[3], lambda: l["a"], lambda: operator.setitem(l, 0, "x"), lambda: s.nope, lambda: s["nope"], lambda: s[0], lambda: setattr(s, "name", "x"), lambda: operator.setitem(s, "name", "x"),
          lambda: setattr(s, "nope", 1), lambda: setattr(s, "number", "x"), lambda: operator.delitem(s, "number"), lambda: delattr(s, "number"), lambda: s.counts[7], lambda: n.append(1)): refused(f)

print("== rings")
inner = api.begin()
r = m.lend_ring(inner)
r.one["x"] = 1
check(r.next.next is r, r.next.prev is r.next.prev, r.next.prev is not r, r.next.prev.id == 1, "x" not in r.other, r.one["x"] == 1, r.other is not r.one)
refused(lambda: setattr(r.next.prev, "id", 5))
api.end(inner)
check(r.next.next is r, r.next.prev.next.id == 2, r.one == {"x": 1}, r.other == {})
class Reads:
    def __init__(self, node): self.node = node
    def __del__(self): count(self.node)
def count(node):
    x = node.next
    counts.append(sys.getrefcount(x)); seen.append(x)
seen, counts = [], []
inner = api.begin(); count(m.lend_ring(inner)); api.end(inner)
for _ in range(30):
    inner = api.begin()
    r = m.lend_ring(inner)
    d = m.lend_dict(inner)
    d["reads"] = Reads(r.next)
    del r, d
    api.end(inner)
gc.collect()
check(len(seen) == 31, all(s.id == 1 and s.next.id == 2 for s in seen[1:]), min(counts) == counts[0])

print("== collected")
def cycle():
    global call
    call = api.begin(); d = build(); d["me"] = [d]; d["PATH"]
    api.end(call)
for _ in range(50): cycle()
gc.collect(); before = sys.getallocatedblocks()
for _ in range(1000): cycle()
gc.collect(); grown = sys.getallocatedblocks() - before
print("level" if grown < 50 else grown)
