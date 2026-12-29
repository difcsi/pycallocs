from pyc_testlib import add_libs
add_libs("relocate")
import elflib
from elflib import relocate as m

# A Python function called from C with a pointer to an Alaska object gets the
# object's one proxy, which it can keep: it follows the object when it moves.
def show(l):
    print(l.a.x, l.b.y)

if not m.passes_handles():
    print("skipped: this alaska calls closures with addresses")
else:
    l = m.make_line(1, 2, 3, 4)
    kept = []
    m.call_with(l, elflib.void.fun(m.line.ptr)(kept.append))
    print(kept[0] is l)
    m.relocate_line(l)
    l.a.x = 10
    print(kept[0].a.x)

    # A closure made after one was freed, maybe where it was.
    for i in range(3):
        m.call_with(l, elflib.void.fun(m.line.ptr)(show))
