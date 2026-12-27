import gc
from pyc_testlib import add_libs
add_libs("inner_hold")
from elflib import inner_hold as m

p = m.make_pair(); a = m.pair_addr(p)
c = m.pair_cell(p)
if m.handles():
    print("skipped: Alaska objects are gc_handle_hold's")
    raise SystemExit
m.free_pair(p)               # C lets go; Python's p still holds it
del c; gc.collect()
print(m.freed(a))
print(p.a, p.b)

c = m.cell_chain()           # the middle cell's proxy holds the middle cell
m.free_middle(); gc.collect()
print(m.through_cell(c))

c = m.untyped_cell()         # untyped: the interior proxy holds the block itself
m.free_block(); gc.collect()
print(m.through(c))
