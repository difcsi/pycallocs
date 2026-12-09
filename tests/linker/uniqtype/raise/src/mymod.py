def boom(x):
    raise ValueError("boom %d" % x)


def notint():
    return "seven"


def toobig():
    return 2**70


def negative():
    return -1


def toobigf():
    return 1e300
