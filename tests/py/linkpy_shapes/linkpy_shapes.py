import ctypes, gc, hashlib, io, json, operator, os, sys, time
import allocs

TEXT, BYTES = 1, 2
obj, size, integer = ctypes.py_object, ctypes.c_size_t, ctypes.c_int
capsule = ctypes.pythonapi.PyCapsule_GetPointer
capsule.restype, capsule.argtypes = ctypes.c_void_p, [obj, ctypes.c_char_p]

class Proxies(ctypes.Structure):
    _fields_ = [("version", integer), ("begin", ctypes.PYFUNCTYPE(obj)), ("end", ctypes.PYFUNCTYPE(integer, obj))]

path = os.path.join(os.environ["PYCALLOCS_TEST_LIBS"], "linkpy_shapes", "linkpy_shapes.so")
m = ctypes.PyDLL(path)
address = capsule(allocs._linkpy, b"allocs._linkpy")
m.setup(ctypes.c_void_p(address))
api = ctypes.cast(address, ctypes.POINTER(Proxies)).contents
for name, args in dict(lend_text=[integer, size, size, obj], lend_int_text=[integer, obj], lend_byte_text=[integer, obj], lend_wrong_shape=[integer, obj], lend_block=[integer, size, size, integer, obj],
                       lend_null=[size, integer, obj], lend_static=[size, obj], lend_shared=[obj], lend_const=[obj], adopt_new=[size, integer, ctypes.c_ssize_t]).items():
    getattr(m, name).restype, getattr(m, name).argtypes = obj, args
m.stays.argtypes = [obj]
m.raw.restype = ctypes.c_ulong
m.set_block.argtypes = [integer, ctypes.c_char_p, size]
m.poke.argtypes = [integer, size, ctypes.c_char]
m.peek.argtypes = [integer, size]
m.fill.argtypes = [size]

def refused(f):
    try: r = f()
    except Exception as e: print(type(e).__name__ + ":", e)
    else: print("accepted", type(r))
def check(*results):
    for i, r in enumerate(results):
        if r is not True: print("wrong:", i, r)
    print(len(results), "checked")

print("version", api.version)
call = api.begin()

print("== text")
target = b"/hello?x=1"
m.set_block(0, target, len(target))
p = m.lend_text(0, 0, 6, call)
q = m.lend_text(0, 0, 6, call)
check(p == "/hello", "/hello" == p, p == q, p != "/hellO", not p == "/hello?", not p == b"/hello", p != 6, not p == "/hellđ",
      hash(p) == hash("/hello"), {"/hello": 1}[p] == 1, {p: 1}["/hello"] == 1, p in {"/hello"},
      len(p) == 6, bool(p), p[0] == "/", p[-1] == "o", p[1:] == "hello", type(p[1:]) is str, list(p) == list("/hello"),
      "ell" in p, "xx" not in p, m.lend_text(0, 1, 3, call) in p,
      p.startswith("/he"), p.startswith(("/x", "/h")), p.startswith(q), p.startswith((q, "x")), p.split(sep=q) == ["", ""], list(reversed(p)) == list("olleh/"), p.split("/") == ["", "hello"], p.replace("/", q) == "/hellohello",
      p.encode("latin-1") == b"/hello", p.upper() == "/HELLO", p.isascii())
check(p + "!" == "/hello!", "!" + p == "!/hello", p + q == "/hello/hello", p * 2 == "/hello/hello", "%s" % p == "/hello",
      f"{p:>8}" == "  /hello", format(p) == "/hello", str(p) == "/hello", type(str(p)) is str, repr(p) == "'/hello'",
      p < "/i", p >= q, "/a" < p, sorted([p, "/a"])[0] == "/a", os.fspath(p) == "/hello", os.path.join(p, "x") == "/hello/x",
      isinstance(p, str), type(p) is not str, isinstance(p, allocs.Proxy), p.__class__ is str)
import copy, pickle
check(type(copy.copy(p)) is str, copy.deepcopy(p) == "/hello", pickle.loads(pickle.dumps(p)) == "/hello")
m.set_block(1, b"42\xe9 1.5", 7)
check(int(m.lend_text(1, 0, 2, call)) == 42, m.lend_text(1, 0, 3, call) == "42\xe9", float(m.lend_text(1, 4, 3, call)) == 1.5,
      m.lend_text(1, 0, 0, call) == "", not m.lend_text(1, 0, 0, call), hash(m.lend_text(1, 0, 0, call)) == hash(""),
      hash(m.lend_text(1, 0, 3, call)) == hash("42\xe9"), m.lend_null(0, TEXT, call) == "",
      m.lend_static(6, call) == "static", m.lend_shared(call) == "/hello")
m.poke(0, 1, b"H")
check(p == "/Hello", hash(p) == hash("/Hello"), p[1] == "H")
refused(lambda: ",".join([p]))
refused(lambda: operator.setitem(p, 0, "x"))
refused(lambda: p.nope)
refused(lambda: p[6])
refused(lambda: p + 1)
refused(lambda: int(p))

class Loud(str):
    def __eq__(self, other): return str.__eq__(self, str(other).upper())
    __hash__ = str.__hash__
class Quiet(str): pass
check(p == Loud("/HELLO"), Loud("/HELLO") == p, p == Quiet("/Hello"), Quiet("/Hello") == p, p != Quiet("x"))

print("== lengths")
refused(lambda: m.lend_text(0, 0, 20, call))
refused(lambda: m.lend_text(0, 6, 5, call))
refused(lambda: m.lend_block(0, 0, 11, BYTES, call))
refused(lambda: m.lend_null(3, TEXT, call))
refused(lambda: m.lend_text(0, 0, 2**64 - 1, call))
refused(lambda: m.lend_text(0, 10, 5, call))
check(m.lend_int_text(6, call) == m.lend_text(0, 0, 6, call), m.lend_byte_text(6, call) == m.lend_text(0, 0, 6, call))
refused(lambda: m.lend_int_text(-1, call))
check(m.stays(m.lend_text(0, 0, 6, call)) == 1, m.stays(m.lend_static(3, call)) == 1, m.stays(m.lend_shared(call)) == 2, m.stays("text") == 0)
refused(lambda: m.adopt_new(10, 0, 11))
refused(lambda: m.lend_wrong_shape(0, call))
refused(lambda: m.lend_wrong_shape(1, call))

print("== bytes")
m.set_block(2, b'{"a": 1}', 8)
b = m.lend_block(2, 0, 8, BYTES, call)
out = io.BytesIO(); out.write(b)
check(b == b'{"a": 1}', b'{"a": 1}' == b, b == bytearray(b'{"a": 1}'), not b == b"", b != '{"a": 1}', b == m.lend_block(2, 0, 8, BYTES, call),
      len(b) == 8, bool(b), bytes(b) == b'{"a": 1}', type(bytes(b)) is bytes, bytes(memoryview(b)[1:4]) == b'"a"', b[0] == 0x7b, b[-1] == 0x7d,
      b[1:4] == b'"a"', type(b[1:4]) is bytes, list(b)[:2] == [0x7b, 0x22], b'"a"' in b, 0x7b in b, b"zz" not in b,
      b.decode() == '{"a": 1}', b.split(b":") == [b'{"a"', b' 1}'], b.startswith(b"{"), json.loads(b) == {"a": 1},
      hashlib.md5(b).digest() == hashlib.md5(b'{"a": 1}').digest(), b"-".join([b, b]) == b'{"a": 1}-{"a": 1}', out.getvalue() == b'{"a": 1}',
      b + b"!" == b'{"a": 1}!', b"!" + b == b'!{"a": 1}', b * 2 == b'{"a": 1}' * 2, hash(b) == hash(b'{"a": 1}'), repr(b) == repr(b'{"a": 1}'),
      isinstance(b, bytes), type(b) is not bytes, isinstance(b, allocs.Proxy), pickle.loads(pickle.dumps(b)) == b'{"a": 1}')
b[0] = 65
memoryview(b)[1] = 66
b[2:4] = b"CD"
check(m.peek(2, 0) == 65, m.peek(2, 1) == 66, b[:4] == b"ABCD")
refused(lambda: operator.setitem(b, 0, 256))
refused(lambda: operator.setitem(b, 8, 1))
refused(lambda: operator.setitem(b, slice(0, 2), b"abc"))
refused(lambda: operator.delitem(b, 0))
c = m.lend_const(call)
check(c == b"const", memoryview(c).readonly, not memoryview(b).readonly)
refused(lambda: operator.setitem(c, 0, 1))
refused(lambda: operator.setitem(memoryview(c), 0, 1))
check(m.lend_block(2, 0, 0, BYTES, call) == b"", m.lend_null(0, BYTES, call) == b"")

print("== views")
m.set_block(2, b"0123456789", 10)
b = m.lend_block(2, 0, 10, BYTES, call)
def both(f):
    ours, theirs = (outcome(f, memoryview(x)) for x in (b, bytearray(b"0123456789")))
    return ours == theirs or (ours, theirs)
def outcome(f, v):
    try: return f(v)
    except Exception as e: return type(e).__name__
reads = [lambda v: v[0], lambda v: v[-1], lambda v: v[10], lambda v: v["a"], lambda v: bytes(v[2:5]), lambda v: bytes(v[::-2]), lambda v: bytes(v[2:8][1:3]), lambda v: v[2:5] == b"234", lambda v: v == b"0123456789",
         lambda v: v != b"", lambda v: b"0123456789" == v, len, lambda v: v.tobytes(), lambda v: v[::3].tobytes(), lambda v: v.tolist(), lambda v: v[::4].tolist(), lambda v: v.hex(), lambda v: list(v), lambda v: 0x31 in v,
         lambda v: (v.nbytes, v.itemsize, v.format, v.ndim, v.shape, v.strides, v.suboffsets, v.readonly, v.c_contiguous, v.f_contiguous, v.contiguous), lambda v: (v[::2].shape, v[::2].strides, v[::2].contiguous),
         lambda v: v.cast("c")[1], lambda v: v.cast("b")[1], lambda v: bytes(v.cast("B")), lambda v: hash(v), lambda v: v.toreadonly().readonly,
         lambda v: v.toreadonly().__setitem__(0, 1), lambda v: v.release(), lambda v: (v.release(), v[0]), lambda v: (v.release(), len(v)), lambda v: isinstance(v, memoryview), lambda v: bytes(memoryview(v[1:3])),
         lambda v: hashlib.md5(v[1:4]).hexdigest(), lambda v: hashlib.md5(v[::2]).hexdigest(), lambda v: b"".join([v, v[1:2]]), lambda v: io.BytesIO(v).read(3), lambda v: int.from_bytes(v[:2], "big"), lambda v: v.index(0x33), lambda v: v.count(0x33),
         lambda v: list(reversed(v))[:2], lambda v: [x for x in v[8:]], lambda v: bool(v), lambda v: bool(v[:0]), lambda v: v.obj == b"0123456789", lambda v: v < v]
results = [both(f) for f in reads]
check(*results)
def written(change):
    m.set_block(2, b"0123456789", 10); b = m.lend_block(2, 0, 10, BYTES, call); a = bytearray(b"0123456789")
    r = [outcome(change, memoryview(x)) for x in (b, a)]
    seen = bytes(m.peek(2, i) for i in range(10))
    return (r[0], seen) == (r[1], bytes(a)) or (r[0], seen, r[1], bytes(a))
check(*map(written, [lambda v: v.__setitem__(0, 65), lambda v: v.__setitem__(-1, 65), lambda v: v.__setitem__(10, 65), lambda v: v.__setitem__(0, 256), lambda v: v.__setitem__(0, b"a"), lambda v: v.__setitem__(slice(0, 2), b"AB"),
                     lambda v: v.__setitem__(slice(0, 2), b"A"), lambda v: v[2:].__setitem__(slice(0, 2), b"AB"), lambda v: v.__setitem__(slice(None, None, 3), b"ABCD"), lambda v: v.__delitem__(0), lambda v: v.cast("c").__setitem__(0, b"Z"),
                     lambda v: v.cast("b").__setitem__(0, -1), lambda v: v[1:4].__setitem__(slice(None), v[2:5]), lambda v: io.BytesIO(b"xyz").readinto(v[4:7])]))
with memoryview(b) as v: check(type(v) is not memoryview, isinstance(v, memoryview), isinstance(v, allocs.Proxy), v.obj is b, bytes(v) == bytes(b), hash(v.toreadonly()) == hash(b"0123456789"))
check(type(memoryview(b"x")) is memoryview, type(memoryview(bytearray(2))) is memoryview, outcome(memoryview, 3) == "TypeError", outcome(memoryview, p) == "TypeError")

print("== utf-8")
UTF8 = 6
def same(f, p, s):
    try: want = f(s)
    except Exception as e: want = type(e)
    try: got = f(p)
    except Exception as e: got = type(e)
    return got == want or (f, got, want)
for text in ("/h\xe9llo \u20ac \U0001f600x", "/plain", "", "\xe9"):
    data = text.encode() or b"x"
    m.set_block(3, data, len(data))
    p, q = (m.lend_block(3, 0, len(text.encode()), UTF8, call) for _ in range(2))
    check(*[same(f, p, text) for f in (str, repr, len, hash, list, bool, lambda t: t[1], lambda t: t[-1], lambda t: t[1:3], lambda t: t == text, lambda t: text == t,
          lambda t: t != text, lambda t: t == "\xc3\xa9", lambda t: t < "/i", lambda t: {text: 1}[t], lambda t: "\u20ac" in t, lambda t: t.upper(), lambda t: t.encode(),
          lambda t: t.split(" "), lambda t: t + "!", lambda t: f"{t:>12}", lambda t: t.isascii(), lambda t: isinstance(t, str))], p == q, type(p) is not str)
m.set_block(3, b"\xffa\xe2\x82", 4)
p = m.lend_block(3, 0, 4, UTF8, call)
check(p == "\ufffda\ufffd", len(p) == 3, m.lend_block(3, 0, 4, TEXT, call) == "\xffa\xe2\x82", p != m.lend_block(3, 0, 4, TEXT, call))
inner = api.begin()
m.set_block(3, "\u20ac".encode(), 3); p, q = m.lend_block(3, 0, 3, UTF8, inner), m.lend_block(3, 0, 3, TEXT, inner)
api.end(inner)
check(p == "\u20ac", q == "\xe2\x82\xac")

print("== held")
m.hold_block.restype, m.hold_static.restype, m.held_byte.argtypes = obj, obj, [size]
m.set_block(3, b"state" * 100, 500)
a, b = m.hold_block(3), m.hold_block(3)
m.free_held(3); del a
others = [m.adopt_new(500, 9, -1) for _ in range(50)]
check(bytes(m.held_byte(i) for i in range(5)) == b"state", m.held_byte(499) == ord("e"))
del b, others
try: m.hold_static()
except ValueError as e: print(str(e).split(" ", 1)[1])

print("== adopted")
def rss():
    with open("/proc/self/statm") as f: return int(f.read().split()[1]) * 4096
for n in (10, 60000, 70000):
    a = m.adopt_new(n, 7, -1)
    v = memoryview(a)
    del a
    gc.collect()
    check(len(v) == n, bytes(v) == b"\x07" * n)
    del v
check(len(m.adopt_new(10, 7, 4)) == 4, m.adopt_new(0, 0, -1) == b"")
for n in (60000, 70000):
    # With time for Alaska, which collects every 50 ms and keeps some room
    def rounds():
        for _ in range(6):
            for _ in range(1000): m.adopt_new(n, 1, -1)
            time.sleep(0.15)
        return rss()
    before = rounds()
    grown = (rounds() - before) >> 20
    print(n, "level" if grown < 100 else f"grew by {grown} MiB of {6000 * n >> 20}")

print("== moving")
if m.has_alaska():
    SIZE = 60000
    fixed = b"0123456789" * (SIZE // 10)
    fives = b"\x05" * SIZE
    def at(view): return ctypes.addressof(ctypes.c_char.from_buffer(view))
    exports = lambda b: ctypes.c_char.from_buffer(b)
    moved = own_moved = held = 0
    wrong = []
    for _ in range(20):
        m.fill(SIZE)
        m.set_block(3, fixed, SIZE)
        own, pinned = m.adopt_new(SIZE, 5, -1), m.adopt_new(SIZE, 5, -1)
        text, body = m.lend_text(3, 0, SIZE, call), m.lend_block(3, 0, SIZE, BYTES, call)
        place, own_place = m.raw(3), at(memoryview(own))
        one, two = exports(pinned), exports(pinned)
        pinned_place = ctypes.addressof(one)
        del one
        m.thin()
        end = time.monotonic() + 0.12
        while time.monotonic() < end:
            wrong += [w for w, right in dict(eq=text == fixed.decode(), bytes=bytes(body) == fixed, own=own == fives, hash=hash(text) == hash(fixed.decode())).items() if not right]
        time.sleep(0.12)    # nobody reads: now they can move
        moved += m.raw(3) != place
        own_moved += at(memoryview(own)) != own_place
        held += ctypes.addressof(exports(pinned)) == pinned_place and bytes(pinned) == fives
        del two
        m.free_block(3)
    check(moved > 2 or moved, own_moved > 2 or own_moved, held == 20 or held, not wrong or wrong[:5])
else:
    print("4 checked")
