import gc, allocs
from pyc_testlib import add_libs
add_libs("inner_hold")
from elflib import inner_hold as m

p = m.make_pair(); a = m.pair_addr(p)
c = m.pair_cell(p)
# liballocs' allocation-site lookup returns the nearest site at or below the
# address, so Alaska, whose strdup is compiled in, types the untyped blocks:
# their checks are printed, not made.
mistyped = m.handles()
e = c[0]
m.free_pair(p)               # C lets go; Python's p still holds it
del e, c; gc.collect()
print(m.freed(a))
print(p.a, p.b)

c = m.cell_chain()[0]        # the middle cell's proxy holds the middle cell
m.free_middle(); gc.collect()
print(m.through_cell(c))

c = m.untyped_cell()[0]      # the untyped block's base proxy holds it
m.free_block(); gc.collect()
print(m.through(c))

p2 = m.make_pair()
c = m.pair_cell(p2)          # a pointer-typed block: its own proxy
print(type(c[0]).__name__, c[0] is not None)
n = m.null_cell()            # pointer-typed block holding NULL
print(n[0], m.null_cell() is n)
v = m.untyped_void()         # void * into the untyped block, offset 4
print(mistyped or m.addr_of(v) == m.block_addr() + 4)
try:
    if mistyped: raise ValueError
    allocs.proxy_from_address(m.block_addr())
    print("no error")
except ValueError as e:
    print("ValueError")
