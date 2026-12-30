import sys


def prefix():
    return sys.prefix


def name():
    import only_here
    return only_here.name


def path():
    return ":".join(sys.path)
