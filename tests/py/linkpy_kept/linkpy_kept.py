import copy, ctypes, gc, hashlib, os, sys, threading, time
import allocs

HEAP, STATIC, SHARED = range(3)
obj, integer, chars, pointer = ctypes.py_object, ctypes.c_int, ctypes.c_char_p, ctypes.c_void_p
capsule = ctypes.pythonapi.PyCapsule_GetPointer
capsule.restype, capsule.argtypes = pointer, [obj, chars]
class Proxies(ctypes.Structure):
    _fields_ = [("version", integer), ("begin", ctypes.PYFUNCTYPE(obj)), ("end", ctypes.PYFUNCTYPE(None, obj))]
m = ctypes.PyDLL(os.path.join(os.environ["PYCALLOCS_TEST_LIBS"], "linkpy_kept", "linkpy_kept.so"))
capsule_address = capsule(allocs._linkpy, b"allocs._linkpy")
m.setup(pointer(capsule_address))
api = ctypes.cast(capsule_address, ctypes.POINTER(Proxies)).contents
USER = ctypes.PYFUNCTYPE(obj, obj, obj)
for name, result, args in [("lend_text", obj, [integer, obj]), ("lend_bytes", obj, [integer, obj]), ("lend_dict", obj, [obj, obj]), ("lend_nodes", obj, [obj]),
                           ("lend_many", obj, [obj]), ("with_stack", obj, [USER, obj]), ("address_of", pointer, [integer]), ("entries_address", pointer, [])]:
    getattr(m, name).restype, getattr(m, name).argtypes = result, args

m.set_shared_byte.argtypes = [integer, ctypes.c_char]
def check(*results):
    for i, r in enumerate(results):
        if r is not True: print("wrong:", i, r)
    print(len(results), "checked")
def at(proxy): return allocs.address_of(proxy) & (1 << 64) - 1

print("== text and bytes")
for lend, real in (m.lend_text, str), (m.lend_bytes, lambda b: bytes(b).decode()):
    kept = []
    for where in HEAP, STATIC, SHARED:
        call = api.begin(); p = lend(where, call); place = m.address_of(where); same = at(p) == place
        api.end(call)
        kept.append((p, same, at(p) == place, real(p)))
    m.spoil()
    check(*[same for _, same, _, _ in kept], kept[0][2], kept[1][2], not kept[2][2], [k[3] for k in kept] == ["heap text", "fixed text", "shared text"],
          [real(k[0]) for k in kept] == ["H" * 9, "F" * 10, "shared text"])
def raising(f):
    try: return f()
    except Exception as e: return type(e).__name__
call = api.begin(); b = m.lend_bytes(SHARED, call); v = memoryview(b); part = v[1:3]
b[0] = 83; v[1] = 72; part[1] = 65
seen = bytes(b), "".join(map(chr, (m.shared_byte(i) for i in range(4)))), hashlib.md5(b).digest() == hashlib.md5(b"SHAred text").digest()
b[0] = 90; m.set_shared_byte(3, b"Q")
seen += chr(m.shared_byte(0)), b[3] == ord("Q")
api.end(call); m.spoil()
check(seen == (b"SHAred text", "SHAr", True, "Z", True), v == b"ZHAQed text", part == b"HA", not v.readonly)
v[0] = 65
check(b[0] == 65, bytes(v) == b"AHAQed text", hashlib.md5(v).digest() == hashlib.md5(b"AHAQed text").digest())
call = api.begin(); b = m.lend_bytes(HEAP, call); c = ctypes.c_char.from_buffer(b); api.end(call); m.spoil()
check(at(b) >> 63 == 1 or ctypes.addressof(c) == at(b), c.value == b"H", bytes(b) == b"H" * 9)

print("== many texts")
want = [chr(97 + i % 26) * (i * 37 % 1500) for i in range(400)]
def many(use):
    call = api.begin()
    result = use(m.lend_many(call))
    api.end(call); m.end_many(); m.spoil()
    return result
every, some, one = many(lambda l: l), many(lambda l: l[::7]), many(lambda l: l[2])
check(list(map(str, every)) == want, list(map(str, some)) == want[::7], one == want[2], every[399] == want[399])
def rounds(n):
    for _ in range(n): every = many(lambda l: l)
    gc.collect(); return sys.getallocatedblocks(), int(open("/proc/self/statm").read().split()[1]) >> 8
rounds(20); blocks, memory = rounds(20); blocks_after, memory_after = rounds(60)
check(blocks_after < blocks + 50, memory_after < memory + 8)

print("== a dict")
thing = ["thing"]
def lent(use):
    call = api.begin()
    result = use(m.lend_dict(thing, call))
    api.end(call)
    return result
texts = {"shared": "shared text", "HTTP_HOST": "heap text", "static": "fixed text", "number": 5, "object": thing}
after = {"shared": "shared text", "HTTP_HOST": "H" * 9, "static": "F" * 10, "number": 5, "object": thing}
last = {**after, "number": 0}   # C has written over its number since
d = lent(lambda d: d)
place = m.entries_address()
check(at(d) == place, d == texts, at(d["HTTP_HOST"]) == m.address_of(HEAP), at(d["static"]) == m.address_of(STATIC), at(d["shared"]) != m.address_of(SHARED))
e = lent(lambda d: d); m.spoil()
check(e == last, e["object"] is thing, list(e) == list(after), len(e) == 5, e["shared"] is e["shared"], "HTTP_HOST" in e)
def change(d): d["new"] = 1; del d["static"]; d["object"] = d["shared"]; return d
d = lent(change); m.set_entry_number(6); live = d["number"]; m.spoil()
check(d == {"shared": "shared text", "HTTP_HOST": "H" * 9, "number": 0, "object": "shared text", "new": 1}, live == 6)
def go_over(d): list(d.items()); return d
d = lent(go_over); m.spoil()
check(d == last)
d = lent(len); p = lent(lambda d: d["shared"]); q = lent(lambda d: [k for k in d][1]); m.spoil()
check(d == 5, p == "shared text", q == "HTTP_HOST")
d = lent(copy.copy); m.spoil()
check(type(d) is dict, d == after)
def failing(d): raise KeyError(d["shared"])
call = api.begin()
try: failing(m.lend_dict(thing, call))
except KeyError as e: error = e
api.end(call); m.spoil()
frame = error.__traceback__.tb_next.tb_frame
check(frame.f_locals["d"] == last, error.args[0] == "shared text")

print("== on the stack")
r = m.with_stack(USER(lambda l, call: l), api.begin())
check(r == ["one", "two"], r[1] == "two", len(r) == 2)
r = m.with_stack(USER(lambda l, call: l[1]), api.begin())
check(r == "two")

print("== a ring")
call = api.begin(); n = m.lend_nodes(call); api.end(call)
m.spoil(); m.set_number(10)
check(n.name == "shared text", n.next.name == "second", n.next.next.number == 10, n.next.next is n, n.next is n.next, n.number == 10)
m.free_nodes()
check(n.next.next.next.number == 2, n.number == 10)
del n

print("== lent after the return")
call = api.begin(); api.end(call)
p = m.lend_text(SHARED, call); d = m.lend_dict(thing, call); m.spoil()
check(p == "shared text", d == last)

print("== what cannot be kept")
call = api.begin(); d = m.lend_dict(thing, call); m.break_text(2); api.end(call); m.spoil()
check(d["shared"] == "shared text", d["HTTP_HOST"] == "H" * 9, raising(lambda: d["static"]) == "ReferenceError", raising(lambda: repr(d)) == "ReferenceError", "static" in d)
call = api.begin(); n = m.lend_nodes(call); m.break_name(); api.end(call); m.spoil()
n.number = 3
check(raising(lambda: n.name) == "ReferenceError", n.next.name == "second", n.number == 3)
m.free_nodes()
del n

print("== an exception, then the end")
m.end_raising.argtypes = [obj, obj]
for lend, expected in (m.lend_text, "shared text"), (m.lend_bytes, b"shared text"), (lambda where, call: m.lend_dict(thing, call), None):
    call = api.begin(); p = lend(SHARED, call)
    raised = raising(lambda: m.end_raising(call, KeyError("the application's")))
    m.spoil()
    check(raised == "KeyError", p == expected if expected else p["shared"] == "shared text")

print("== threads")
wrong = 0
def reader(d):
    global wrong
    end = time.monotonic() + 0.02
    while time.monotonic() < end:
        wrong += d["shared"] != "shared text" or str(d["shared"]) != "shared text"
for _ in range(50):
    call = api.begin(); d = m.lend_dict(thing, call)
    t = threading.Thread(target=reader, args=(d,)); t.start()
    time.sleep(0.005)
    api.end(call); m.spoil(); t.join()
check(wrong == 0)

print("== level")
def rss():
    with open("/proc/self/statm") as f: return int(f.read().split()[1]) * 4096 >> 20
def cycle(d): d["me"] = [d]
def hold(d): return d
for name, use in dict(nothing=lambda d: d["shared"] and None, kept=hold, cycle=cycle).items():
    for _ in range(300): lent(use); m.spoil()
    gc.collect(); blocks, memory = sys.getallocatedblocks(), rss()
    for _ in range(3000): lent(use); m.spoil()
    gc.collect()
    grown = sys.getallocatedblocks() - blocks, rss() - memory
    print(name, "level" if grown[0] < 50 and grown[1] < 12 else grown)
