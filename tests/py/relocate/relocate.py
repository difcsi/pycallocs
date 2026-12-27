from pyc_testlib import add_libs
add_libs("relocate")
from elflib import relocate as m

p = m.make_point(3, 7)
before = m.backing_addr(p)
print(p.x, p.y)

m.relocate_point(p)
after = m.backing_addr(p)

print(p.x, p.y)
p.x = 42
print(p.x, p.y)
print(m.backing_addr(p) == after)
print(before != after)

# An array resized in place: a proxy made afterwards sees the new length, exactly.
a = m.make_ints(3)
for i in range(3):
    a[i] = i + 1
m.resize_ints(a, 5)
print(len(a))
b = m.same_ints(a)
print(len(b))
for i in range(3, 5):
    b[i] = i + 1
print(b)
m.resize_ints(a, 2)
print(len(a))
try:
    a[2]
except IndexError:
    print("IndexError")
c = m.same_ints(a)
print(len(c))
print(c)


# An array that compaction moves: a proxy made afterwards still has its type and
# its exact length, and the contents came along.
import time
d = m.make_mover()
at = m.ints_addr(d)
deadline = time.monotonic() + 10
while m.ints_addr(d) == at and time.monotonic() < deadline:
    time.sleep(0.01)
print(m.ints_addr(d) != at)
e = m.same_ints(d)
print(len(e))
print(e[0], e[44], sum(e))

# A field's proxy, made before the object moved, follows it; dropping it leaves
# the object held.
import allocs
l = m.make_line(1, 2, 3, 4)
before = allocs.debug_handle_info(l)[2]
a = l.a
m.relocate_line(l)
l.a.x = 10
print(a.x)
del a
import gc; gc.collect()
print(l.b.y)
print(allocs.debug_handle_info(l)[2] == before)

# A raw address of the object, from C, is proxied through its handle.
r = m.raw_line(l)
print(r is l)
print(r.a.x)
print(allocs.proxy_from_address(m.backing_addr(l)) is l)
