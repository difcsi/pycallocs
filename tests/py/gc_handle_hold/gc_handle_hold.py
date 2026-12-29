import gc, time
from pyc_testlib import add_libs
add_libs("gc_handle_hold")
from elflib import gc_handle_hold as m

if not m.has_collector():
    print("skipped: this Alaska has no collector, so a proxy's hold is for good")
    raise SystemExit

def collect_for(secs, done):
    gc.collect()
    end = time.monotonic() + secs
    while not done() and time.monotonic() < end:
        m.collect()
        time.sleep(0.01)

def collect_until(done): collect_for(5, done)
def collect_wait(): collect_for(1, lambda: False)

n = m.make_node(); r = m.raw(n)
print(m.held(n))             # the proxy's policy is on the object
m.free_node(n)
print(m.live(r))             # Python still holds it
del n; collect_until(lambda: not m.live(r))
print(m.live(r))

n = m.make_node(); r = m.raw(n)      # never freed by C
del n; collect_until(lambda: not m.live(r))
print(m.live(r))             # collected once Python lets go

n = m.make_node(); r = m.raw(n)
m.set_slot(n); del n; collect_wait()
print(m.live(r))             # C's global still refers to it
m.clear_slot(); collect_until(lambda: not m.live(r))
print(m.live(r))

# A proxy of an interior address, read through a pointer cell, holds nothing of
# its own: the object's base proxy holds it.
p = m.make_pair(); r = m.raw_pair(p)
c = m.pair_cell(p); e = c[0]; m.clear_cell()
del e, c; collect_wait()
print(m.live(r))             # Python's p still holds it
m.free_pair(p)
c = m.pair_cell(p); e = c[0]; m.clear_cell()
del e, c; collect_wait()
print(m.live(r))
print(p.a, p.b)
del p; collect_until(lambda: not m.live(r))
print(m.live(r))

# An object liballocs has no type for, reached only through a pointer: its base
# proxy (a byte array) holds it.
c = m.untyped_cell()[0]; r = m.raw_untyped()
print(m.untyped_has_type())
m.free_untyped(); collect_wait()
print(m.live(r))
print(m.through(c))
del c; collect_until(lambda: not m.live(r))
print(m.live(r))
