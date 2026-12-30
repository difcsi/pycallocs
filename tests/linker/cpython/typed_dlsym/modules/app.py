def add(a, b):
    return a + b


first_add = add


def other_add(a, b):
    return a + b + 1


class Class:
    def __init__(self, a, b):
        self.sum = a + b


class Callable:
    def __call__(self, a, b):
        return a + b

    def method(self, a, b):
        return a * b


instance = Callable()
method = instance.method
number = 7


def undeclared(a):
    return a


def other_type(x):
    return x


def swapped(p):
    p.first += 1
    return p


def shared(a, b=100):
    return a + b


shared_as_one = shared
