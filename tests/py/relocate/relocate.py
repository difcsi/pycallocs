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
b = m.same_ints(a)
print(len(b))
for i in range(3, 5):
    b[i] = i + 1
print(b)
m.resize_ints(a, 2)
c = m.same_ints(a)
print(len(c))
print(c)

