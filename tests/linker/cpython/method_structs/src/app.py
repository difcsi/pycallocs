import sys
import weakref


class Counter:
    objects = weakref.WeakSet()

    def __init__(self, start):
        self.n = start
        Counter.objects.add(self)

    def add(self, n):
        self.n += n
        return self.n

    def value(self):
        return self.n

    def twin(self):
        return Counter(self.n)


class Incomplete:
    def add(self, n):
        return n

    def value(self):
        return 0


class Wrong(Incomplete):
    value = 5

    def twin(self):
        return self


class Chain:
    def __init__(self, n):
        self.n = n

    def next(self):
        return Chain(self.n + 1) if self.n < 3 else None

    def value(self):
        return self.n


first = counter = Counter(0)
incomplete = Incomplete()


def make(start):
    return Counter(start)


def make_incomplete(start):
    return Incomplete()


def make_wrong(start):
    return Wrong()


def make_raising(start):
    raise ValueError('no counter')


def same(start):
    return first


def make_chain(start):
    return Chain(start)


def is_counter(object):
    return isinstance(object, Counter)


def is_add(object):
    return object == first.add


def alive():
    return len(Counter.objects)


def refs():
    return sys.getrefcount(first) + sys.getrefcount(Counter)


def replace_counter():
    global counter
    counter = Counter(50) if counter is first else first


class Hooked(Incomplete):
    hook = None

    def twin(self):
        return self

    @property
    def add(self):
        Hooked.hook()
        return Counter(0).add


hooked = Hooked()


def hook_adds(hook):
    Hooked.hook = hook


class Words:
    def delete(self, n):
        return -n

    def throw(self):
        return 9


words = Words()


def make_words():
    return words
