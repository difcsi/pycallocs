import gc, threading, time
from pyc_testlib import add_libs
add_libs("gc_handle_hold")
try:
    from elflib import gc_handle_hold as m
except ImportError:
    print("skipped: the fixture is built with Alaska only")
    raise SystemExit
if not m.has_collector() or not m.threads_can_join():
    print("skipped: this Alaska has no collector, or no alaska_join_thread")
    raise SystemExit

# C called on a thread of Python's holds an object in a local alone, while
# collections run.
def work():
    for i in range(3):
        n = m.make_node()
        n.value = 100 + i
        m.set_slot(n)
        del n
        gc.collect()
        print(m.take_slot(400))
for _ in range(2):
    t = threading.Thread(target=work)
    t.start()
    t.join()

# Collections go on once those threads have ended.
n = m.make_node(); r = m.raw(n)
del n; gc.collect()
end = time.monotonic() + 5
while m.live(r) and time.monotonic() < end:
    m.collect()
    time.sleep(0.01)
print(m.live(r))
