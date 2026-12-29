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
for name, args in dict(lend_text=[integer, size, size, obj], lend_wrong_shape=[integer, obj], lend_block=[integer, size, size, integer, obj],
                       lend_null=[size, integer, obj], lend_static=[size, obj], lend_shared=[obj], adopt_new=[size, integer, ctypes.c_ssize_t]).items():
    getattr(m, name).restype, getattr(m, name).argtypes = obj, args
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
      p.startswith("/he"), p.startswith(("/x", "/h")), p.startswith(q), p.split("/") == ["", "hello"], p.replace("/", q) == "/hellohello",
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

print("== lengths")
refused(lambda: m.lend_text(0, 0, 20, call))
refused(lambda: m.lend_text(0, 6, 5, call))
refused(lambda: m.lend_block(0, 0, 11, BYTES, call))
refused(lambda: m.lend_null(3, TEXT, call))
refused(lambda: m.lend_text(0, 0, 2**64 - 1, call))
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
check(m.lend_block(2, 0, 0, BYTES, call) == b"", m.lend_null(0, BYTES, call) == b"")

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
    moved = own_moved = held = 0
    wrong = []
    for _ in range(20):
        m.fill(SIZE)
        m.set_block(3, fixed, SIZE)
        own, pinned = m.adopt_new(SIZE, 5, -1), m.adopt_new(SIZE, 5, -1)
        text, body = m.lend_text(3, 0, SIZE, call), m.lend_block(3, 0, SIZE, BYTES, call)
        place, own_place = m.raw(3), at(memoryview(own))
        one, two = memoryview(pinned), memoryview(pinned)
        pinned_place = at(one)
        one.release()
        m.thin()
        end = time.monotonic() + 0.12
        while time.monotonic() < end:
            wrong += [w for w, right in dict(eq=text == fixed.decode(), bytes=bytes(body) == fixed, own=own == fives, hash=hash(text) == hash(fixed.decode())).items() if not right]
        time.sleep(0.12)    # nobody reads: now they can move
        moved += m.raw(3) != place
        own_moved += at(memoryview(own)) != own_place
        held += at(two) == pinned_place and bytes(two) == fives
        two.release()
        m.free_block(3)
    check(moved > 2 or moved, own_moved > 2 or own_moved, held == 20 or held, not wrong or wrong[:5])
else:
    print("4 checked")
