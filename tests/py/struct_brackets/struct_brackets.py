from pyc_testlib import add_libs
add_libs("composite", "nested_struct", "inheritance", "arrays")
from elflib import composite, nested_struct, inheritance, arrays

def refused(f):
    try: f()
    except Exception as e: text = type(e).__name__ + ": " + str(e)
    else: text = "accepted"
    print(text)
    return text

p = composite.hello_world(1, 2.5)
print(p["hello"], p["world"], p["hello"] == p.hello)
p["hello"] = 5
print(p.hello)
print(composite.sum_hw(p))

o = nested_struct.make_outstruct(1, 2, 3, 4)
print(o["a"]["data2"], o["b"].data1)
o["b"]["data1"] = 30
print(o)

l = inheritance.leaf()
l["id"] = 2
print(l["id"], l.id, l["derivated"]["base"]["id"])

refused(lambda: p["nope"])
refused(lambda: p["__class__"])
refused(lambda: p[0])
refused(lambda: p.__setitem__("nope", 1))
print(refused(lambda: p.__setitem__("hello", "text")) == refused(lambda: setattr(p, "hello", "text")))
refused(lambda: p.__delitem__("hello"))
refused(lambda: iter(p))
refused(lambda: len(p))

a = arrays.make_named_array(2)
a[1].first_name.__init__("Sam")
print(a[1]["first_name"][0:3], len(a))

# Pointers to structs: by name as by attribute, by number as before.
n = arrays.make_int_array(3)
n[0] = 7
n[-1] = 9
print(n[0], n[2])
refused(lambda: n.__setitem__(3, 1))
refused(lambda: n.__setitem__("x", 1))
refused(lambda: n.__setitem__(slice(0, 1), [1]))
refused(lambda: n.__delitem__(0))
b = a[0:1]
print(type(b) is type(p), str(b["first_name"]) == str(b.first_name), len(b))
refused(lambda: b["nope"])
