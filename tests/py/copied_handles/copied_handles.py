import gc, time
from pyc_testlib import add_libs
add_libs("copied_handles")
from elflib import copied_handles as m

if not m.has_collector():
    print("skipped: this Alaska has no collector, so nothing here is ever freed")
    raise SystemExit

def settle(done=lambda: False, secs=1):
    end = time.monotonic() + secs
    while not done() and time.monotonic() < end:
        gc.collect()
        m.collect()
        time.sleep(0.01)

def gone(r):
    settle(lambda: not m.live(r), 5)
    return not m.live(r)

def churn(): return [m.node(-1, -1) for _ in range(50)]

# Copies that come and go leave the counts as they were.
h = m.make_holder(m.make_node(7)); r = m.raw(h.p)
def copies():
    c = m.by_value(h)
    d = m.holder(c)
    e = m.nest(1, d)
settle(); before = m.count_in(h)
for _ in range(20): copies()
settle()
print(m.live(r), m.count_in(h) == before)

# A copy holds what it refers to, and lets go of it.
c = m.by_value(h); m.drop(h); settle()
print(m.live(r), c.p.value)
del c
print(gone(r))

# The same for an object Python made.
n = m.node(8, 0); h = m.make_holder(n); c = m.by_value(h)
m.drop(h); del n; settle(); junk = churn()
print(c.p.value)

# A struct, and an array of structs, that Python made.
n = m.make_node(9); r = m.raw(n); s = m.holder(n, 1); del n; settle()
print(m.live(r))
del s
print(gone(r))
n = m.make_node(1); r = m.raw(n); p = m.node(2, 0)
a = m.holder.array([m.holder(n, 1), m.holder(p, 2)])
del n, p; settle(); junk = churn()
print(m.live(r), a[0].p.value, a[1].p.value)
del a
print(gone(r))

# A slot of a C object that moves holds what Python knows until C clears it.
b = m.make_big(); r = m.raw_big(b); m.hold_big(b)
at = m.slot_at(); m.move_holder()
print(m.slot_at() != at)
m.free_big(b); del b; settle()
print(m.live(r))
m.let_go()
print(gone(r))
