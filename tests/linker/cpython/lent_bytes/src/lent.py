import sys

big = bytes(range(256)) * 8

class Sub(bytes): pass

def body(which):
    global big
    if which == 0: return big
    if which == 1: return [big, big, b"", b"end"]
    if which == 2: return bytes(100000)
    if which == 3: return Sub(b"a subclass")
    if which == 4: return 4

def copy(): return big
def address(): return id(big) + bytes.__basicsize__ - 1
def references(): return sys.getrefcount(big)

def drop():
    global big
    big = b"other"
    return 0
