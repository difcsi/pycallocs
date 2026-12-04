from pyc_testlib import add_libs
add_libs("bintree", "closures")
import sys, allocs, elflib
from elflib import bintree, closures
root = bintree.bintree(5)
for v in (2, 8, 1, 3): bintree.bst_insert(root, v)
def show(label, f):
    try: print(label, f())
    except Exception as e: print(label, "raised", type(e).__name__)
show("same child proxy while alive:", lambda: root.left is root.left)
show("child types equal:", lambda: type(root.left) is type(root.right))
show("re-proxied child value:", lambda: (root.left.val, root.left.val))
show("address stable across re-proxy:", lambda: allocs.address_of(root.left) == allocs.address_of(root.left))
try:
    raise KeyError("probe")
except KeyError:
    x = root.left; del x
    print("exception kept across proxy death:", sys.exc_info()[0].__name__)
c = elflib.int.fun(elflib.int)(lambda i: i + 1)
show("closure address proxied:", lambda: type(allocs.proxy_from_address(allocs.address_of(c))).__name__)
show("closure still callable:", lambda: closures.fold_int(5, c))
