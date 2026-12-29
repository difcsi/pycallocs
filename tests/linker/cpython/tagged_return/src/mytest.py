import sys

VALUES = [b"a\0b", b"", 7, 2.5, True, None, "text", 2**40, bytes(300), b"xyz"]

def get(which):
    if which == 100:
        raise ValueError("boom")
    if which == 101:
        sys.exit(3)
    if which == 102:
        del globals()["gone"]
        return None
    return VALUES[which]

def get_tiny(which):
    return VALUES[which]

OWN = b"own bytes"
def get_own(): return OWN
def own_address(): return id(OWN) + bytes.__basicsize__ - 1

def get_narrow(which):
    return [65, 1.5, 1e300, float("inf"), 256][which]

def gone(which):
    return 1
